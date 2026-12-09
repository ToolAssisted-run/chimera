/* The view models with no window: what a script, the MCP server or a test
 * sees. No Qt is linked here; the dispatcher is drained by hand.
 *
 *   test_vm [<synth-box package> <synth test rom> [<synth movies dir> <synth goldens dir>]]
 *
 * Without the package and rom the machine tests are skipped (exit 77 when
 * nothing else ran). */

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <clocale>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <utility>
#include <mutex>
#include <regex>
#include <set>
#include <string>
#include <thread>
#include <tuple>

#ifndef _WIN32
#include <dlfcn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#endif

#include "chimera/vm/bindings.hpp"
#include "chimera/vm/config_names.hpp"
#include "chimera/vm/config_store.hpp"
#include "chimera/vm/controls_vm.hpp"
#include "chimera/vm/hotkeys_vm.hpp"
#include "chimera/vm/cores_vm.hpp"
#include "chimera/vm/firmware.hpp"
#include "chimera/vm/hex_editor_vm.hpp"
#include "chimera/vm/branches_vm.hpp"
#include "chimera/vm/gamepads.hpp"
#include "chimera/vm/help_vm.hpp"
#include "chimera/vm/issue_report.hpp"

/* the engine's miniz, to read a report's zip back */
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "../../../../extern/miniz/miniz.h"
#include "chimera/vm/media_maker_vm.hpp"
#include "chimera/vm/cache_manager_vm.hpp"
#include "chimera/vm/lua_bridge.hpp"
#include "chimera/vm/lua_console_vm.hpp"
#include "chimera/vm/mcp_vm.hpp"
#include "chimera/vm/tool_windows_vm.hpp"
#include "chimera/vm/new_project_vm.hpp"
#include "chimera/vm/core_tool_vm.hpp"
#include "chimera/vm/piano_roll_vm.hpp"
#include "chimera/vm/process_stamp.hpp"
#include "chimera/vm/crash_notes.hpp"
#include "chimera/vm/customize_vm.hpp"
#include "chimera/vm/messages_vm.hpp"
#include "chimera/vm/display_vm.hpp"
#include "chimera/vm/page_cache.hpp"
#include "chimera/vm/paths_vm.hpp"
#include "chimera/vm/firmware_vm.hpp"
#include "chimera/vm/config_files_vm.hpp"
#include "chimera/vm/data_folder_vm.hpp"
#include "chimera/vm/precompiled_vm.hpp"
#include "chimera/vm/script_vm.hpp"
#include "chimera/vm/idle_eye.hpp"
#include "chimera/vm/encoder_vm.hpp"
#include "chimera/vm/host_input_vm.hpp"
#include "chimera/vm/game_vm.hpp"
#include "chimera/vm/forms_vm.hpp"
#include "chimera/vm/comm_vm.hpp"
#include "chimera/vm/sql_vm.hpp"
#ifndef _WIN32
#include <sys/mman.h>
#endif
#include "chimera/vm/nut_muxer.hpp"
#include "chimera/vm/subprocess.hpp"
#include "chimera/vm/macro_tool_vm.hpp"
#include "chimera/vm/ram_search_vm.hpp"
#include "chimera/vm/ram_watch_vm.hpp"
#include "chimera/vm/watch_values.hpp"
#include "chimera/vm/sound.hpp"
#include "chimera/vm/european_clock.hpp"
#include "chimera/vm/settings_vm.hpp"
#include "chimera/vm/themes_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "chimera/engine.h"

using namespace chimera::vm;

static int failures = 0, checks = 0;
/* Every test's session seeks at once (Turbo seek on), as the checks wait
 * for the frame; Turbo seek off, which plays to the frame, has a test of its own */
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)
/* a test's folder taken away; on Windows a file still open (a machine not
 * closed, a handle kept) is not removed, and that is a failure, not the end
 * of the program */
#define removeTree(folder) \
	do { \
		std::error_code removeEc_; \
		std::filesystem::remove_all(folder, removeEc_); \
		checks++; \
		if (removeEc_) { std::fprintf(stderr, "FAIL %s:%d: %s not removed: %s\n", __FILE__, __LINE__, std::filesystem::path(folder).string().c_str(), removeEc_.message().c_str()); failures++; } \
	} while (0)
/* a text compared, what it was said when it is not */
#define CHECK_TEXT(got, want) \
	do { \
		checks++; \
		const std::string got_ = (got), want_ = (want); \
		if (got_ != want_) { std::fprintf(stderr, "FAIL %s:%d: %s was \"%s\", not \"%s\"\n", __FILE__, __LINE__, #got, got_.c_str(), want_.c_str()); failures++; } \
	} while (0)

namespace {

class ManualDispatcher : public Dispatcher
{
public:
	void post(std::function<void()> fn) override
	{
		std::lock_guard<std::mutex> lock(m_);
		q_.push_back(std::move(fn));
	}
	int pump()
	{
		std::deque<std::function<void()>> now;
		{
			std::lock_guard<std::mutex> lock(m_);
			now.swap(q_);
		}
		for (auto &fn : now) fn();
		return static_cast<int>(now.size());
	}
	/* drains until cond holds or the time runs out */
	template <class F>
	bool until(F cond, double seconds)
	{
		const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
		while (std::chrono::steady_clock::now() < end)
		{
			pump();
			if (cond()) return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		pump();
		return cond();
	}

private:
	std::mutex m_;
	std::deque<std::function<void()>> q_;
};

/* a script written to a file of its own, for the console to open, as
 * Chimera's opens scripts; the folder goes when the tests end */
std::filesystem::path scriptFolder()
{
	static const std::filesystem::path dir = std::filesystem::temp_directory_path() /
		("chimera-test-scripts-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directories(dir);
	return dir;
}
std::string scriptFile(const std::string &code, const std::string &name)
{
	const std::filesystem::path p = scriptFolder() / (name + ".lua");
	std::ofstream(p, std::ios::binary) << code;
	return p.string();
}

/* A game runs only in a project (owner, 2026-10-26), so a test that plays a
 * game makes one, as the New Project window would: the package's core, the
 * game copied beside the project in the slot that takes its kind of file
 * (else the first), every setting that applies at the package's default.
 * Written to `project`, or to a folder of its own when none is named. */
std::filesystem::path gameProject(const std::string &package, const std::string &game, std::filesystem::path project = {},
	const std::string &title = {})
{
	namespace fs = std::filesystem;
	static int made = 0;
	if (project.empty())
		project = scriptFolder() / ("game-" + std::to_string(++made)) / (fs::path(game).stem().string() + ".chimeraProject");
	fs::create_directories(project.parent_path());
	const fs::path beside = project.parent_path() / fs::path(game).filename();
	std::error_code ec;
	if (!fs::equivalent(beside, game, ec)) fs::copy_file(game, beside, fs::copy_options::overwrite_existing);
	json::Json cfg, fileSlots;
	std::string jerr, sha;
	const char *perr = nullptr;
	if (ce_package *pk = ce_package_open(package.c_str(), &perr))
	{
		uint64_t len = 0;
		if (const uint8_t *d = ce_package_entry(pk, "waterbox.config", &len))
			json::parse(std::string_view(reinterpret_cast<const char *>(d), static_cast<size_t>(len)), cfg, jerr);
		if (const uint8_t *d = ce_package_entry(pk, "file_slots.json", &len))
			json::parse(std::string_view(reinterpret_cast<const char *>(d), static_cast<size_t>(len)), fileSlots, jerr);
		sha = ce_package_sha1(pk) != nullptr ? ce_package_sha1(pk) : "";
		ce_package_free(pk);
	}
	std::string ext = fs::path(game).extension().string();
	if (!ext.empty()) ext.erase(0, 1);
	for (char &ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
	std::string slotId = "rom";
	if (const json::Json *list = fileSlots.find("slots"); list != nullptr && !list->items.empty())
	{
		if (const json::Json *id = list->items[0].find("id")) slotId = id->text;
		for (const json::Json &slot : list->items)
		{
			bool takes = false;
			if (const json::Json *formats = slot.find("formats"))
				for (const json::Json &f : formats->items)
				{
					std::string e = f.text;
					for (char &ch : e) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
					takes = takes || e == ext;
				}
			if (takes)
			{
				if (const json::Json *id = slot.find("id")) slotId = id->text;
				break;
			}
		}
	}
	ce_project *p = ce_project_new();
	const json::Json *coreName = cfg.find("coreName"), *version = cfg.find("version");
	ce_project_set_core(p, coreName != nullptr ? coreName->text.c_str() : "", version != nullptr ? version->text.c_str() : "", sha.c_str());
		const char *error = nullptr;
	ce_project_file_add(p, beside.filename().string().c_str(), slotId.c_str(), beside.string().c_str(), &error);
	json::Json slotMap, files, recorded, none;
	slotMap.kind = recorded.kind = none.kind = json::Json::Kind::Object;
	files.kind = json::Json::Kind::Array;
	files.items.push_back(json::Json::string(beside.filename().string()));
	slotMap.members.emplace_back(slotId, files);
	if (const json::Json *decl = cfg.find("settings"))
	{
		const json::Json *machineSetting = cfg.find("machineSetting");
		for (size_t i : SettingsViewModel::applicable(decl->items, json::write(slotMap), none, machineSetting != nullptr ? machineSetting->text : ""))
		{
			const json::Json *name = decl->items[i].find("name"), *v = decl->items[i].find("default");
			if (name != nullptr && v != nullptr) recorded.members.emplace_back(name->text, *v);
		}
	}
	ce_project_set_settings_text(p, json::write(recorded).c_str(), &error);
	ce_project_set_title(p, title.empty() ? fs::path(game).stem().string().c_str() : title.c_str());
	ce_project_save(p, project.string().c_str(), &error);
	ce_project_free(p);
	return project;
}
/* ...and opened in the session */
std::filesystem::path openGame(SessionViewModel &session, const std::string &package, const std::string &game, std::string &error,
	std::filesystem::path project = {}, const std::string &title = {})
{
	project = gameProject(package, game, project, title);
	session.run("openProject", {project.string(), package}, error);
	return project;
}

class Sample : public ViewModel
{
public:
	explicit Sample(Dispatcher &d) : ViewModel("sample", d)
	{
		expose("count", "a number anyone may set", count, true);
		expose("label", "a text only the view model sets", label);
		command("add", "adds to count", {"amount"}, [this](const Args &a, std::string &error) -> Value {
			int64_t n = 0;
			if (!arg(a, 0, n, error)) return {};
			count.set(count.get() + n);
			return count.get();
		}, &armed);
	}
	Property<int64_t> count{0};
	Property<std::string> label{"x"};
	Property<bool> armed{true};
};

void signalsAndProperties()
{
	Property<int64_t> p{1};
	int seen = 0;
	Connection c = p.changed.connect([&] { seen++; });
	p.set(1);
	CHECK(seen == 0);
	p.set(2);
	CHECK(seen == 1);
	c.disconnect();
	p.set(3);
	CHECK(seen == 1);

	/* a slot that disconnects another during the same emit: the other is not called */
	Signal<> s;
	int first = 0, second = 0;
	Connection c2;
	Connection c1 = s.connect([&] { first++; c2.disconnect(); });
	c2 = s.connect([&] { second++; });
	s.emit();
	CHECK(first == 1 && second == 0);

	/* a connection that outlives its signal ends quietly */
	Connection late;
	{
		Signal<int> gone;
		late = gone.connect([](int) {});
	}
	late.disconnect();
}

void registry()
{
	ManualDispatcher d;
	Sample vm(d);
	std::string error;
	CHECK(vm.get("count") && std::get<int64_t>(*vm.get("count")) == 0);
	CHECK(vm.set("count", int64_t{5}, error) && vm.count.get() == 5);
	CHECK(vm.set("count", 7.0, error) && vm.count.get() == 7); /* a script's whole real number */
	CHECK(!vm.set("count", std::string("many"), error) && error.find("cannot be") != std::string::npos);
	CHECK(!vm.set("label", std::string("y"), error) && error.find("cannot be set") != std::string::npos);
	CHECK(!vm.set("nothing", int64_t{1}, error) && error.find("no property") != std::string::npos);
	auto r = vm.run("add", {int64_t{3}}, error);
	CHECK(r && std::get<int64_t>(*r) == 10);
	CHECK(!vm.run("add", {}, error) && error.find("missing") != std::string::npos);
	vm.armed.set(false);
	CHECK(!vm.run("add", {int64_t{1}}, error) && error.find("cannot run now") != std::string::npos);
	CHECK(!vm.run("subtract", {}, error) && error.find("no command") != std::string::npos);
	CHECK(vm.properties().size() == 2 && vm.commands().size() == 1);
}

/* A script reaches a view model only through its registry */
void lua()
{
	ManualDispatcher d;
	Sample vm(d);
	LuaBridge lua;
	std::vector<std::string> lines;
	lua.onLog = [&](const std::string &l) { lines.push_back(l); };
	lua.add(vm);
	std::string error;
	CHECK(lua.run("print(chimera.sample.count, chimera.sample.label)", "t1", error));
	CHECK(lines.size() == 1 && lines[0] == "0\tx");
	CHECK(lua.run("chimera.sample.count = 4; print(chimera.sample.add(3))", "t2", error));
	CHECK(vm.count.get() == 7 && lines.back() == "7");
	/* the view model's own refusals come back as Lua errors, with its words */
	CHECK(!lua.run("chimera.sample.label = 'y'", "t3", error) && error.find("cannot be set") != std::string::npos);
	CHECK(!lua.run("chimera.sample.add('lots')", "t4", error) && error.find("argument 1 cannot be") != std::string::npos);
	CHECK(!lua.run("return chimera.sample.nothing", "t5", error) && error.find("no property or command nothing") != std::string::npos);
	CHECK(lua.run("local ok, e = pcall(chimera.sample.add); print(ok, e)", "t6", error));
	CHECK(lines.back().rfind("False\t", 0) == 0 && lines.back().find("missing") != std::string::npos);
	/* onFrame functions run on every frame; one that fails is said each time and kept, as Chimera's */
	CHECK(lua.run("n = 0; chimera.onFrame(function() n = n + 1 end); chimera.onFrame(function() error('boom') end)", "t7", error));
	lua.frameDone();
	lua.frameDone();
	CHECK(lua.run("print(n)", "t8", error) && lines.back() == "2");
	int failed = 0, said = 0;
	for (const auto &l : lines)
	{
		failed += l.find("boom") != std::string::npos;
		said += l == "error running function attached by the event OnFrameEnd";
	}
	CHECK(failed == 2 && said == 2);
	/* what an MCP server would list: the same names, from the same registry */
	const std::string d1 = lua.describe();
	CHECK(d1.find("\"name\": \"sample\"") != std::string::npos && d1.find("\"name\": \"add\"") != std::string::npos &&
		d1.find("\"params\": [\"amount\"]") != std::string::npos && d1.find("\"settable\": false") != std::string::npos);
}

/* The console, as Chimera's: scripts opened into a list and started, each
 * toggled, paused, moved and taken out; what they print; the line typed into;
 * the list kept as a session file and read back; what a script registers its
 * own, called after each frame and gone when it stops */
std::string readFile(const std::filesystem::path &p);

void luaConsole()
{
	namespace fs = std::filesystem;
	ManualDispatcher d;
	Sample vm(d);
	LuaBridge lua;
	lua.add(vm);
	LuaConsoleViewModel console(d, lua);
	lua.add(console);
	std::string error;
	RowModel &out = *console.rowLists()[0].model;
	RowModel &list = *console.rowLists()[1].model;
	RowModel &fns = *console.rowLists()[2].model;
	auto cell = [](RowModel &m, int64_t r, int32_t c) {
		std::string t;
		fromValue(m.cell(r, c), t);
		return t;
	};
	auto lastLine = [&] { return cell(out, out.rowCount() - 1, 0); };
	auto lineBack = [&](int64_t n) { return cell(out, out.rowCount() - 1 - n, 0); };
	auto run = [&](const char *name, Args args = {}) { return console.run(name, args, error); };

	/* a script that ends at once with nothing registered stops at once */
	const std::string once = scriptFile("print(chimera.sample.add(2) * 10)", "once");
	run("openScript", {once});
	CHECK(lastLine() == "20" && list.rowCount() == 1 && cell(list, 0, 0) == "once" && cell(list, 0, 1) == once);
	CHECK(cell(list, 0, 2) == "stopped" && console.summary.get() == "1 script (0 active, 0 paused)" && console.changes.get());
	/* a failing one says why */
	run("openScript", {scriptFile("chimera.sample.nothing()", "bad")});
	CHECK(lastLine().find("no property or command nothing") != std::string::npos && cell(list, 1, 2) == "stopped");
	/* one waiting for frames runs on; one that registers runs on after its code ends */
	const std::string hooks = scriptFile("seen = 0\nevent.onframeend(function() seen = seen + 1 end, 'counter')\n"
		"event.onexit(function() print('bye', seen) end)", "hooks");
	run("openScript", {scriptFile("n = 0\nwhile true do n = n + 1 emu.frameadvance() end", "loop")});
	run("openScript", {hooks});
	CHECK(cell(list, 2, 2) == "running" && cell(list, 3, 2) == "running" && console.summary.get() == "4 scripts (2 active, 0 paused)");
	console.frameDone();
	console.frameDone();
	run("execute", {std::string("n, seen")});
	CHECK(lastLine() == "3\t2" && console.running.get() && console.anyEnabled.get());
	/* the window's part of a frame, and the list it shows, ask the scripts'
	 * thread nothing: what they show comes with the frame (issue 404: in
	 * the window each question waited for the frame the machine was running) */
	{
		int asked = 0;
		lua.toScripts = [&asked](const std::function<void()> &job) {
			asked++;
			job();
			return true;
		};
		const LuaBridge::Seen seen = lua.seen();
		CHECK(asked == 1 && seen.running && seen.states.size() == 2);
		asked = 0;
		console.afterFrame(seen);
		CHECK(cell(list, 2, 2) == "running" && cell(list, 3, 2) == "running" && console.running.get());
		CHECK(asked == 0);
		lua.toScripts = nullptr;
	}
	/* paused: its code waits; what it registered is still called, as Chimera's */
	run("select", {int64_t{2}, std::string("only")});
	CHECK(console.selectedCount.get() == 1 && console.selectedScripts.get() == 1 && list.cell(2, 4) == Value(true));
	run("pause");
	CHECK(cell(list, 2, 2) == "paused" && console.summary.get() == "4 scripts (2 active, 1 paused)");
	console.frameDone();
	run("execute", {std::string("n, seen")});
	CHECK(lastLine() == "3\t3");
	run("pause");
	CHECK(cell(list, 2, 2) == "running");
	/* the functions registered, by event then name, each with its id */
	CHECK(console.functionCount.get() == 2 && fns.rowCount() == 2 && cell(fns, 0, 0) == "OnExit" && cell(fns, 0, 1) == "Anonymous");
	CHECK(cell(fns, 1, 0) == "OnFrameEnd" && cell(fns, 1, 1) == "counter" && cell(fns, 1, 2).size() == 36 && cell(fns, 1, 2)[8] == '-');
	CHECK(run("callFunction", {cell(fns, 1, 2)}) == Value(true));
	run("execute", {std::string("seen")});
	CHECK(lastLine() == "4");
	/* toggled off: its OnExit functions called, then everything of it gone */
	run("select", {int64_t{3}, std::string("only")});
	run("toggle");
	CHECK(lastLine() == "bye\t4" && cell(list, 3, 2) == "stopped" && console.functionCount.get() == 0 && console.lastScript.get() == hooks);
	/* Toggle Last Lua Script starts it again, and stops it again */
	CHECK(run("toggleLast") == Value(true) && console.functionCount.get() == 2);
	CHECK(run("toggleLast") == Value(false) && console.functionCount.get() == 0);
	/* a script's own unregistered by name and by id */
	run("execute", {std::string("a = event.onframeend(function() end, 'one') b = event.onframestart(function() end, 'two')")});
	CHECK(console.functionCount.get() == 2);
	run("execute", {std::string("event.unregisterbyname('one'), event.unregisterbyname('one'), event.unregisterbyid(b)")});
	CHECK(lastLine() == "True\tFalse\tTrue" && console.functionCount.get() == 0);
	/* moved, a separator put before the selected row */
	run("select", {int64_t{0}, std::string("only")});
	run("moveDown");
	CHECK(cell(list, 0, 0) == "bad" && cell(list, 1, 0) == "once" && list.cell(1, 4) == Value(true));
	run("insertSeparator");
	CHECK(list.rowCount() == 5 && list.cell(1, 3) == Value(true) && cell(list, 1, 2).empty() && cell(list, 2, 0) == "once");
	CHECK(console.summary.get() == "4 scripts (1 active, 0 paused)");
	/* the session written as Chimera writes it */
	const fs::path session = scriptFolder() / "test.luases";
	CHECK(run("saveSessionAs", {session.string()}).has_value() && !console.changes.get() && console.status.get() == "test.luases saved.");
	{
		std::ifstream in(session, std::ios::binary);
		std::stringstream ss;
		ss << in.rdbuf();
#ifdef _WIN32
		CHECK(ss.str() == "0 .\\bad.lua\r\n---\r\n0 .\\once.lua\r\n1 .\\loop.lua\r\n0 .\\hooks.lua\r\n");
#else
		CHECK(ss.str() == "0 ./bad.lua\n---\n0 ./once.lua\n1 ./loop.lua\n0 ./hooks.lua\n");
#endif
	}
	/* a new session: every script stopped, the list empty */
	run("newSession");
	CHECK(list.rowCount() == 0 && !console.running.get() && console.lines.get() == 0 && console.sessionPath.get().empty());
	/* read back: the scripts marked to run started, the output empty, as Chimera's */
	run("openSession", {session.string()});
	CHECK(list.rowCount() == 5 && cell(list, 3, 0) == "loop" && cell(list, 3, 2) == "running" && cell(list, 0, 2) == "stopped");
	CHECK(console.lines.get() == 0 && console.status.get() == "test.luases" && !console.changes.get());
	CHECK(console.recentSessions.get() == session.string() && console.recentScripts.get().find(hooks) != std::string::npos);
	/* the typed line: values tab between, a table shallowly a key a line, (no return) when nothing came back */
	run("execute", {std::string("1 + 1, 'x'")});
	CHECK(lastLine() == "2\tx");
	run("execute", {std::string("{10, x = 'y'}")});
	CHECK(lineBack(2) == "1: 10" && lineBack(1) == "\"x\": \"y\"" && lastLine().empty());
	run("execute", {std::string("local z = 1")});
	CHECK(lastLine() == "(no return)");
	run("execute", {std::string("print('hi')")});
	CHECK(lastLine() == "hi");
	run("execute", {std::string("emu.frameadvance()")});
	CHECK(lastLine() == "emu.frameadvance() can not be called from the console");
	run("execute", {std::string("syntax error here")});
	CHECK(lastLine().find("input") != std::string::npos);
	/* Up and Down through the lines typed */
	CHECK(run("recall", {int64_t{1}}) == Value(std::string("syntax error here")));
	CHECK(run("recall", {int64_t{1}}) == Value(std::string("emu.frameadvance()")));
	CHECK(run("recall", {int64_t{-1}}) == Value(std::string("syntax error here")));
	CHECK(run("recall", {int64_t{-1}}) == Value(std::string()));
	/* console.write writes no line end */
	run("execute", {std::string("console.write('a') console.write('b') console.log('c')")});
	CHECK(lastLine() == "abc");
	/* past 100 writes at once, the rest is not shown */
	run("execute", {std::string("for i = 1, 150 do print(i) end")});
	CHECK(lineBack(2) == "100" && lastLine() == "Flood warning! Message cap reached, suppressing output.");
	/* the output's lines picked and copied */
	const int64_t last = out.rowCount() - 1;
	run("selectOutput", {last - 2, std::string("only")});
	run("selectOutput", {last, std::string("range")});
	CHECK(run("copyOutput") == Value(std::string("100\n\nFlood warning! Message cap reached, suppressing output.\n")));
	CHECK(out.cell(last - 1, 1) == Value(true) && out.cell(last - 3, 1) == Value(false));
	/* sorted by name, then the other way round */
	run("sort", {std::string("Script")});
	CHECK(cell(list, 1, 0) == "bad" && cell(list, 4, 0) == "once");
	run("sort", {std::string("Script")});
	CHECK(cell(list, 0, 0) == "once" && cell(list, 3, 0) == "bad");
	/* a new script from the template, made in the Lua folder; a copy beside the first */
	console.luaFolder.set((scriptFolder() / "Lua").string());
	const fs::path fresh = scriptFolder() / "fresh.lua";
	CHECK(run("newScript", {fresh.string()}) == Value(fresh.string()));
	CHECK(fs::exists(scriptFolder() / "Lua" / ".template.lua") && fs::file_size(fresh) == fs::file_size(scriptFolder() / "Lua" / ".template.lua"));
	CHECK(list.rowCount() == 6 && cell(list, 5, 0) == "fresh" && cell(list, 5, 2) == "stopped");
	run("select", {int64_t{5}, std::string("only")});
	CHECK(run("duplicateName") == Value((scriptFolder() / "fresh (1).lua").string()));
	run("duplicate", {(scriptFolder() / "fresh (1).lua").string()});
	CHECK(list.rowCount() == 7 && cell(list, 6, 0) == "fresh (1)" && fs::exists(scriptFolder() / "fresh (1).lua"));
	/* taken out: stopped and gone */
	int64_t loopRow = -1;
	for (int64_t i = 0; i < list.rowCount(); i++)
		if (cell(list, i, 0) == "loop") loopRow = i;
	run("select", {loopRow, std::string("only")});
	run("remove");
	CHECK(list.rowCount() == 6 && !console.running.get() && console.changes.get());
	/* a script's code runs in its own folder, as Chimera's: dofile and io.open find files beside it; the program's folder is back after */
	const fs::path before = fs::current_path();
	std::ofstream(scriptFolder() / "helper.lua", std::ios::binary) << "helped = 41 + 1";
	run("openScript", {scriptFile("dofile('helper.lua') print('helped', helped) local f = io.open('beside.txt', 'w') f:write('here') f:close()", "folder")});
	CHECK(lastLine() == "helped\t42" && fs::exists(scriptFolder() / "beside.txt") && fs::current_path() == before);
	/* closed: its OnConsoleClose functions called, every script stopped, the list and output emptied */
	run("openScript", {hooks});
	run("execute", {std::string("closing = false event.onconsoleclose(function() closing = true end)")});
	run("closed");
	CHECK(list.rowCount() == 0 && console.lines.get() == 0 && !console.running.get() && console.sessionPath.get().empty());
	run("execute", {std::string("closing")});
	CHECK(lastLine() == "True");
	/* Restore Defaults: Chimera's settings back */
	console.disableOnLoad.set(true);
	console.toggleAllIfNoneSelected.set(false);
	console.reloadOnChange.set(true);
	run("restoreDefaults");
	CHECK(!console.disableOnLoad.get() && console.toggleAllIfNoneSelected.get() && !console.reloadOnChange.get());
	/* Help > Lua Functions List: its documentation's words, the window's
	 * functions found in it, those the window lacks marked unavailable,
	 * deprecated ones marked, undocumented ones besides */
	{
		json::Json listed;
		std::string why;
		CHECK(json::parse(std::get<std::string>(*run("functionsList")), listed, why));
		auto find = [&](const std::string &library, const std::string &name) -> const json::Json * {
			for (const json::Json &e : listed.items)
				if (e.find("library")->text == library && e.find("name")->text == name) return &e;
			return nullptr;
		};
		const json::Json *onframeend = find("event", "onframeend");
		CHECK(onframeend != nullptr && onframeend->find("returns")->text == "string" &&
			onframeend->find("params")->text == "(function luaf, [string name = nil])" &&
			onframeend->find("description")->text.rfind("Calls the given lua function at the end of each frame", 0) == 0 &&
			!onframeend->find("unavailable")->boolean);
		const json::Json *range = find("memory", "readbyterange");
		CHECK(range != nullptr && range->find("deprecated")->boolean && range->find("returns")->text == "zero-based table");
		/* a canvas's functions, which no global table holds, are listed as here */
		const json::Json *canvas = find("LuaCanvas", "DrawText");
		CHECK(canvas != nullptr && !canvas->find("unavailable")->boolean);
		/* one with no documentation is listed too */
		const std::string mixed = LuaConsoleViewModel::functionsList(R"x([{"library": "extra", "name": "thing", "params": "a, b"}])x");
		const bool own = mixed.find(R"x("library":"extra","name":"thing","params":"(a, b)")x") != std::string::npos ||
						 mixed.find(R"x("library": "extra", "name": "thing", "params": "(a, b)")x") != std::string::npos;
		CHECK(own);
	}
}

/* Every tool window's Settings items, as Chimera's: Save Window Position on
 * and the others off at first; the place kept only while Save Window
 * Position is on; Restore Defaults forgets the tool's own */
void toolWindows()
{
	ManualDispatcher d;
	ToolWindowsViewModel tw(d);
	std::string error;
	CHECK(tw.option("luaConsole", "save") && !tw.option("luaConsole", "top") && !tw.option("luaConsole", "float"));
	CHECK(tw.run("place", {std::string("luaConsole"), int64_t{10}, int64_t{20}, int64_t{700}, int64_t{400}}, error) == Value(true));
	CHECK(tw.settings.get() == "{\"luaConsole\": {\"x\": 10, \"y\": 20, \"w\": 700, \"h\": 400}}");
	CHECK(tw.run("setOption", {std::string("luaConsole"), std::string("top"), true}, error).has_value() && tw.option("luaConsole", "top"));
	CHECK(tw.run("setOption", {std::string("tastudio"), std::string("float"), true}, error).has_value() && tw.option("tastudio", "float"));
	/* Save Window Position off: the place is forgotten, and no longer kept */
	tw.run("setOption", {std::string("luaConsole"), std::string("save"), false}, error);
	CHECK(tw.settings.get() == "{\"luaConsole\": {\"top\": true, \"save\": false}, \"tastudio\": {\"float\": true}}");
	CHECK(tw.run("place", {std::string("luaConsole"), int64_t{1}, int64_t{2}, int64_t{3}, int64_t{4}}, error) == Value(false));
	CHECK(!tw.run("setOption", {std::string("luaConsole"), std::string("wide"), true}, error) && error.find("no option wide") != std::string::npos);
	/* files dropped, sorted as Chimera's: one of a kind opens, in its order (the game first, the project last);
	 * several of a kind open none; a state or cheat file is said not to open by dropping */
	CHECK(tw.run("sortFiles", {std::string("/a/run.chimeraProject\n/a/s.LUA\n/a/game.nes\n/a/w.wch\n/a/x.luases\n")}, error) ==
		Value(std::string("open\tgame\t/a/game.nes\nopen\twatch\t/a/w.wch\nopen\tluaSession\t/a/x.luases\nopen\tlua\t/a/s.LUA\n"
						  "open\tproject\t/a/run.chimeraProject\n")));
	CHECK(tw.run("sortFiles", {std::string("/a/1.lua\n/a/2.lua\n/a/q.chimerastate")}, error) ==
		Value(std::string("say\tq.chimerastate: Chimera does not open this kind of file by dropping it\n"
						  "say\t2 files of one kind were dropped; drop them one at a time\n")));
	/* Restore Defaults: the tool's own options and place gone, the others' kept */
	tw.run("restoreDefaults", {std::string("luaConsole")}, error);
	CHECK(tw.settings.get() == "{\"tastudio\": {\"float\": true}}" && tw.option("luaConsole", "save") && !tw.option("luaConsole", "top"));
	/* a window brought back whole onto a screen (issue 704): two screens side by side, the left one at negative x,
	 * each with its taskbar left out */
	{
		using Area = ToolWindowsViewModel::Area;
		const std::vector<Area> screens{{0, 0, 1920, 1040}, {-1280, 0, 1280, 984}};
		auto kept = [&](Area a) { return ToolWindowsViewModel::keptOnScreen(a, screens); };
		/* whole on a screen: where it is */
		CHECK((kept({100, 100, 720, 600}) == Area{100, 100, 720, 600}));
		CHECK((kept({-1200, 50, 720, 600}) == Area{-1200, 50, 720, 600}));
		/* past the right edge, half off: pulled in */
		CHECK((kept({1800, 100, 720, 600}) == Area{1200, 100, 720, 600}));
		/* on no screen at all: onto the nearest, whole */
		CHECK((kept({5000, -3000, 720, 600}) == Area{1200, 0, 720, 600}));
		CHECK((kept({-9000, 400, 720, 600}) == Area{-1280, 384, 720, 600}));
		/* below the taskbar: its title bar back above it */
		CHECK((kept({300, 1030, 720, 600}) == Area{300, 440, 720, 600}));
		/* across both, more on the left: onto the left one */
		CHECK((kept({-600, 0, 720, 600}) == Area{-720, 0, 720, 600}));
		/* larger than the screen it is on: as large as it */
		CHECK((kept({-1300, -10, 2000, 1200}) == Area{-1280, 0, 1280, 984}));
		/* no screens known: as it is */
		CHECK((ToolWindowsViewModel::keptOnScreen({5000, 5000, 10, 10}, {}) == Area{5000, 5000, 10, 10}));
	}
}

/* Firmware is found by its hash when one is pinned (the project's first),
 * else by its name, else by the one file its size and name hints point at;
 * and only what the settings call for is asked for at all */
void firmware()
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-fw-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "sub");
	auto write = [&](const fs::path &p, const std::string &bytes) { std::ofstream(p, std::ios::binary) << bytes; };
	write(dir / "anything.rom", "the pinned bios");
	write(dir / "sub" / "BIOS.BIN", "named");
	write(dir / "NDS_Bios7i.bin", std::string(16, 'a'));
	write(dir / "custom.rom", "a custom bios");
	char sha[41], custom[41];
	ce_sha1_hex(reinterpret_cast<const uint8_t *>("the pinned bios"), 15, sha);
	ce_sha1_hex(reinterpret_cast<const uint8_t *>("a custom bios"), 13, custom);
	const auto index = indexFirmware({dir.string()});
	CHECK(index.size() == 4);
	auto decl = [](const std::string &text) {
		json::Json j;
		std::string e;
		json::parse(text, j, e);
		return j;
	};
	std::string how;
	const FirmwareFile *f = findFirmware(decl(std::string(R"({"id":"a","sha1":")") + sha + "\"}"), "", index, how);
	CHECK(f != nullptr && f->name == "anything.rom" && how == "by its hash");
	f = findFirmware(decl(std::string(R"({"id":"a","sha1":")") + sha + "\"}"), custom, index, how);
	CHECK(f != nullptr && f->name == "custom.rom" && how == "by the hash the project pins");
	CHECK(findFirmware(decl(R"({"id":"a","sha1":"0000000000000000000000000000000000000000","name":"BIOS.BIN"})"), "", index, how) == nullptr);
	/* an entry listing other dumps of the same file ("sha1s"): a file of any
	 * of them is found by its hash, and is the core's own, not one of the
	 * person's (ares' Game Boy Color boot ROM, dumped with and without the
	 * cartridge header's gap) */
	{
		const std::string other = std::string(R"({"id":"a","sha1":"0000000000000000000000000000000000000000","sha1s":[")") + custom + "\"]}";
		f = findFirmware(decl(other), "", index, how);
		CHECK(f != nullptr && f->name == "custom.rom" && how == "by its hash");
		const std::vector<std::string> accepted = acceptedSha1s(decl(other));
		CHECK(accepted.size() == 2 && accepted[0] == "0000000000000000000000000000000000000000" && accepted[1] == custom);
		CHECK(acceptsSha1(decl(other), custom) && !acceptsSha1(decl(other), sha));
		/* one hash listed twice, or in lower case, is one */
		std::string lowerCustom = custom;
		for (char &c : lowerCustom) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		CHECK(acceptedSha1s(decl(std::string(R"({"id":"a","sha1":")") + custom + R"(","sha1s":[")" + lowerCustom + "\"]}")).size() == 1);
		/* an entry that pins a hash is never matched by its name hints alone */
		CHECK(hintCandidates(decl(std::string(R"({"id":"c","size":16,"nameHints":["7i"],"sha1s":[")") + custom + "\"]}"), index).empty());
		CHECK(acceptedSha1s(decl(R"({"id":"b","name":"bios.bin"})")).empty());
	}
	/* an entry that names its known dumps and takes any other file of its
	 * size as the person's own ("acceptAny", user-decided 2026-12-04) */
	{
		const std::string any = std::string(R"({"id":"a","size":15,"label":"Pinned v1","acceptAny":true,"sha1":")") + sha +
			R"(","sha1s":["0000000000000000000000000000000000000000",{"sha1":")" + custom + R"(","label":"Custom v2"}]})";
		const json::Json a = decl(any);
		/* a labelled item is a known dump like any other: found by its hash, the core's own */
		CHECK(acceptedSha1s(a).size() == 3 && acceptsSha1(a, custom) && acceptsAnyFile(a));
		f = findFirmware(decl(std::string(R"({"id":"a","acceptAny":true,"sha1":"1111111111111111111111111111111111111111","sha1s":[{"sha1":")") + custom +
							 R"(","label":"Custom v2"}]})"),
			"", index, how);
		CHECK(f != nullptr && f->name == "custom.rom" && how == "by its hash");
		/* named: the entry's label for its own hash, an item's for its; none for a dump with no name */
		CHECK(knownDumpLabel(a, sha) == "Pinned v1" && knownDumpLabel(a, custom) == "Custom v2");
		CHECK(knownDumpLabel(a, "0000000000000000000000000000000000000000").empty() && knownDumpLabel(a, "1234").empty());
		/* what a file is to it: a known dump, another of its size the person's own, another size refused */
		CHECK(takeFirmware(a, custom, 13, false) == FirmwareTake::Known);
		CHECK(takeFirmware(a, "2222222222222222222222222222222222222222", 15, false) == FirmwareTake::Own);
		CHECK(takeFirmware(a, "2222222222222222222222222222222222222222", 16, false) == FirmwareTake::WrongSize);
		/* an entry without the key: exact files only, and its label is the
		 * release it stands for, never a dump's name (older packages as before) */
		const json::Json exact = decl(std::string(R"({"id":"a","size":15,"label":"Pinned v1","sha1":")") + sha + "\"}");
		CHECK(!acceptsAnyFile(exact) && knownDumpLabel(exact, sha).empty());
		CHECK(takeFirmware(exact, "2222222222222222222222222222222222222222", 15, false) == FirmwareTake::Refused);
		CHECK(takeFirmware(exact, "2222222222222222222222222222222222222222", 15, true) == FirmwareTake::Own);
		CHECK(takeFirmware(exact, sha, 15, false) == FirmwareTake::Known);
		CHECK(takeFirmware(decl(R"({"id":"b","name":"bios.bin"})"), "2222222222222222222222222222222222222222", 3, false) == FirmwareTake::Unpinned);
		CHECK(!acceptsAnyFile(decl(R"({"id":"a","acceptAny":"true","sha1":"00"})")));
	}
	f = findFirmware(decl(R"({"id":"b","name":"bios.bin"})"), "", index, how);
	CHECK(f != nullptr && f->name == "BIOS.BIN" && how == "by its name");
	f = findFirmware(decl(R"({"id":"c","size":16,"nameHints":["7i"]})"), "", index, how);
	CHECK(f != nullptr && f->name == "NDS_Bios7i.bin" && how == "by its size and name");
	write(dir / "other_7i.bin", std::string(16, 'b'));
	CHECK(findFirmware(decl(R"({"id":"c","size":16,"nameHints":["7i"]})"), "", indexFirmware({dir.string()}), how) == nullptr);
	/* two different dumps the hints point at: both candidates, for the person to choose (issue 349) */
	CHECK(hintCandidates(decl(R"({"id":"c","size":16,"nameHints":["7i"]})"), indexFirmware({dir.string()})).size() == 2);
	CHECK(hintCandidates(decl(R"({"id":"c","size":16,"nameHints":["7i"],"sha1":"00"})"), indexFirmware({dir.string()})).empty());
	/* a name and a size declared: the file of that name and that size, not
	 * another machine's of the same name found first (issue 379: the PC-88's
	 * font.rom taken for the PC-98's FONT.ROM) */
	{
		const fs::path fonts = dir.string() + "-fonts";
		fs::create_directories(fonts / "pc88");
		fs::create_directories(fonts / "pc98");
		write(fonts / "pc88" / "font.rom", std::string(2048, 'x'));
		write(fonts / "pc98" / "font.rom", std::string(4096, 'y'));
		const auto both = indexFirmware({(fonts / "pc88").string(), (fonts / "pc98").string()});
		f = findFirmware(decl(R"({"id":"FONT.ROM","name":"FONT.ROM","size":4096,"nameHints":["font"]})"), "", both, how);
		CHECK(f != nullptr && f->size == 4096 && how == "by its name");
		/* only the other machine's: not found, for the person to choose */
		CHECK(findFirmware(decl(R"({"id":"FONT.ROM","name":"FONT.ROM","size":4096})"), "", indexFirmware({(fonts / "pc88").string()}), how) == nullptr);
		std::error_code ec;
		fs::remove_all(fonts, ec);
	}
	{
		/* said in the Firmware window as Chimera says it */
		FirmwareViewModel::Row row;
		row.candidates = 3;
		CHECK(row.statusText() == "3 candidates - choose one with Set...");
		row.candidates = 1;
		CHECK(row.statusText() == "not found");
	}
	/* the engine says what is needed: here only with Load BIOS on */
	const json::Json fwDecl = decl(R"([{"id":"b","display":"The BIOS","name":"bios.bin","requiredWhen":{"setting":"loadBios","is":true}}])");
	const json::Json setDecl = decl(R"([{"name":"loadBios","type":"bool","default":false}])");
	json::Json none, on, noPins;
	none.kind = json::Json::Kind::Object;
	json::parse(R"({"loadBios":true})", on, how);
	CHECK(neededFirmware(fwDecl, setDecl, "{}", none, noPins, index).empty());
	const auto needs = neededFirmware(fwDecl, setDecl, "{}", on, noPins, index);
	CHECK(needs.size() == 1 && needs[0].id == "b" && needs[0].path.find("BIOS.BIN") != std::string::npos && needs[0].sha1.size() == 40);
	CHECK(needs[0].required);
	/* entries that share an id, one for each version a setting picks: the
	 * one the setting's value calls for, its default when nothing is chosen
	 * (issue 390), never another with the same id */
	{
		const json::Json versions = decl(R"([{"id":"player","display":"Player 32","sha1":"AAAA","requiredWhen":{"setting":"build","is":"32"}},
			{"id":"player","display":"Player 24","sha1":"BBBB","requiredWhen":{"setting":"build","is":"24"}}])");
		const json::Json buildDecl = decl(R"([{"name":"build","type":"enum","options":["32","24"],"default":"32"}])");
		json::Json old;
		json::parse(R"({"build":"24"})", old, how);
		const auto standard = neededFirmware(versions, buildDecl, "{}", none, noPins, index);
		const auto older = neededFirmware(versions, buildDecl, "{}", old, noPins, index);
		CHECK(standard.size() == 1 && standard[0].declIndex == 0 && standard[0].display == "Player 32");
		CHECK(older.size() == 1 && older[0].declIndex == 1 && older[0].display == "Player 24");
	}
	/* one the package says the core starts without, not found: listed, and
	 * not required, so an open does not refuse for it (as Chimera's) */
	{
		const auto optional = neededFirmware(decl(R"([{"id":"eeprom","name":"eeprom.bin","size":256,"required":false}])"), setDecl, "{}", none, noPins, index);
		CHECK(optional.size() == 1 && optional[0].path.empty() && !optional[0].required);
	}
	removeTree(dir);
}

/* Numbers as JSON writes them (review, 2026-10-26): its grammar, not only
 * its characters; a dot whatever the locale; no NaN; a whole number too big
 * for 64 bits read without ending the program */
/* The renderer a project runs with, and so whether Chimera offers it the GPU:
 * a package of several machines whose renderer is one machine's (the ares
 * core's Nintendo 64) asks for none on its other machines, and a machine's own
 * default comes before the setting's */
void projectRendererChoice()
{
	auto parsed = [](const std::string &text) {
		json::Json j;
		std::string e;
		json::parse(text, j, e);
		return j;
	};
	const json::Json config = parsed(R"({"machineSetting": "machine",
		"settings": [{"name": "machine", "type": "enum", "options": ["gb", "n64", "n64dd"], "default": "gb"},
		             {"name": "renderer", "type": "enum", "options": ["vulkan-hw"], "default": "vulkan-hw", "when": ["n64", "n64dd"]}],
		"machines": [{"id": "N64DD", "when": ["n64dd"], "settingOverrides": {"renderer": {"default": "other-hw"}}}]})");
	CHECK(projectRenderer(config, parsed(R"({"machine": "n64"})")) == "vulkan-hw");
	CHECK(projectRenderer(config, parsed(R"({"machine": "gb"})")).empty());
	CHECK(projectRenderer(config, parsed("{}")).empty());
	CHECK(projectRenderer(config, parsed(R"({"machine": "n64dd"})")) == "other-hw");
	CHECK(projectRenderer(config, parsed(R"({"machine": "gb", "renderer": "software"})")) == "software");
	/* a package of one machine, as before */
	const json::Json single = parsed(R"({"settings": [{"name": "renderer", "type": "enum", "options": ["software", "opengl-hw"], "default": "opengl-hw"}]})");
	CHECK(projectRenderer(single, parsed("{}")) == "opengl-hw");
	CHECK(projectRenderer(parsed("{}"), parsed("{}")).empty());
}

/* Why the core stopped, as The core stopped window shows it (issue 745): a
 * core that prints in colour (ESC [ ... m, as the reporter's did) shows no
 * square and no "[m", other control characters are gone but a tab, the
 * reason starts with a capital in any language, and the core's last lines
 * that miniBox joins with " | " are one to a line, an empty line between */
void stoppedReasonLayout()
{
	const std::string death = "the core did not finish a frame in 20 seconds. It said: "
		"\x1b[0;37m[Kernel.Fs] <Info> close: Closing /app0/eventnameid.txt\x1b[m | "
		"\x1b[31mred\x1b[0m\tand \x07" "bell\r | \x1b]0;title\x07\x1b[1;3";
	CHECK(stoppedReasonText(death) ==
		"The core did not finish a frame in 20 seconds. It said:\n"
		"[Kernel.Fs] <Info> close: Closing /app0/eventnameid.txt\n\n"
		"red\tand bell");
	CHECK(printableCoreText("a\x1b[38;5;196mb\x1b(Bc\x1b" "7d\x01\x7f" "e\xc2\x9b" "f\n\xc3\xa9") == "abcdef\n\xc3\xa9");
	/* no last lines: the reason alone; the engine's own reasons in other languages */
	CHECK(stoppedReasonText("the core aborted") == "The core aborted");
	CHECK(stoppedReasonText("\xd1\x8f\xd0\xb4\xd1\x80\xd0\xbe") == "\xd0\xaf\xd0\xb4\xd1\x80\xd0\xbe");   /* ядро: Ядро */
	CHECK(stoppedReasonText("\xce\xbf \xcf\x80") == "\xce\x9f \xcf\x80");   /* ο π: Ο π */
	CHECK(stoppedReasonText("\xc3\xa7" "ekirdek") == "\xc3\x87" "ekirdek");   /* çekirdek: Çekirdek */
	CHECK(stoppedReasonText("\xe3\x82\xb3\xe3\x82\xa2") == "\xe3\x82\xb3\xe3\x82\xa2");   /* コア, as it was */
	CHECK(stoppedReasonText("").empty());
}

void jsonNumbers()
{
	auto parses = [](const std::string &text) {
		json::Json j;
		std::string e;
		return json::parse(text, j, e);
	};
	CHECK(parses("[0, -1, 1.5, 2e3, -0.25E-2]"));
	CHECK(!parses("[-]") && !parses("[1-2]") && !parses("[01]") && !parses("[1.]") && !parses("[.5]") && !parses("[1e]") && !parses("[+1]"));
	CHECK(json::Json::number(0.1).text == "0.1" && json::Json::number(0.5).number() == 0.5);
	CHECK(json::Json::number(std::nan("")).kind == json::Json::Kind::Null);
	CHECK(json::Json::number(HUGE_VAL).kind == json::Json::Kind::Null);
	/* under a decimal comma, where the system has one */
	const std::string was = std::setlocale(LC_NUMERIC, nullptr);
	if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8") != nullptr || std::setlocale(LC_NUMERIC, "de_DE") != nullptr)
	{
		json::Json j;
		std::string e;
		CHECK(json::Json::number(0.5).text == "0.5");
		CHECK(json::parse("2.25", j, e) && j.number() == 2.25);
		std::setlocale(LC_NUMERIC, was.c_str());
	}
	else
		std::printf("SKIP jsonNumbers: no decimal-comma locale here\n");
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-json-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	const std::string file = (dir / "settings.json").string();
	std::ofstream(file) << R"({"sample.count": 99999999999999999999})";
	{
		ManualDispatcher d;
		ConfigStore store(file);
		Sample vm(d);
		store.keep(vm, "count");
		CHECK(store.problem().empty());
	}
	removeTree(dir);
}

/* Turbo seek is on at first (user-decided, 2026-12-07, issue 738): a config
 * that never set it has it on, and keeps no word of it until it is changed;
 * a config that set it, off or on, keeps what it set */
void turboSeekDefault()
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-turbo-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	const std::string file = (dir / "settings.json").string();
	ManualDispatcher d;
	InputLog inputs;
	auto read = [&] {
		std::ifstream in(file, std::ios::binary);
		return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	};
	{
		SessionViewModel session(d, inputs);
		CHECK(session.turboSeek.get());
	}
	/* a config from before, which never set it */
	std::ofstream(file, std::ios::binary | std::ios::trunc) << R"({"session.autoRestore": true})";
	{
		ConfigStore store(file);
		SessionViewModel session(d, inputs);
		store.keep(session, "turboSeek");
		CHECK(session.turboSeek.get());
		CHECK(read().find("turboSeek") == std::string::npos);
		/* turned off: written, and off the next time */
		session.turboSeek.set(false);
		CHECK(read().find("\"session.turboSeek\": false") != std::string::npos);
	}
	{
		ConfigStore store(file);
		SessionViewModel session(d, inputs);
		store.keep(session, "turboSeek");
		CHECK(!session.turboSeek.get());
	}
	/* set on, as a config that had it on says */
	std::ofstream(file, std::ios::binary | std::ios::trunc) << R"({"session.turboSeek": true})";
	{
		ConfigStore store(file);
		SessionViewModel session(d, inputs);
		store.keep(session, "turboSeek");
		CHECK(session.turboSeek.get());
	}
	removeTree(dir);
}

/* What a long seek's question says of Turbo seek (issue 739): nothing while
 * it is on; off, where it is, and how long the seek would take with it once
 * the machine has replayed frames (the speed a turbo seek goes at), else no
 * time, as nothing says yet how fast this machine replays */
void longSeekTurboNote()
{
	CHECK_TEXT(SessionViewModel::turboNote(true, 2000, 120000), "");
	CHECK_TEXT(SessionViewModel::turboNote(true, 0, 120000), "");
	CHECK_TEXT(SessionViewModel::turboNote(false, 0, 120000),
		"\n\nTurbo seek is off. With Turbo seek on (in TAStudio's Playback box), a seek like this is much faster, as no frame is "
		"drawn on the way.");
	CHECK_TEXT(SessionViewModel::turboNote(false, 1000, 120000),
		"\n\nTurbo seek is off. With Turbo seek on (in TAStudio's Playback box), this seek would take about 2m 0s, as no frame "
		"is drawn on the way.");
}

/* The speed and time a long seek's question and a branch's load give (issue
 * 739's follow-up). A replay with nothing drawn - a branch's load, a seek with
 * Turbo seek - is timed at the replay speed the machine has measured; before
 * any replay it gives no speed and no time, where it said "At 60 fps" (the
 * estimate's fallback) and overstated it: the reporter's 1,099,041 frames
 * then replayed at 454 a second, 40 minutes, not 5 hours. Played (Turbo seek
 * off) the speed is the one asked for, as before. */
void longSeekQuestionSpeed()
{
	using S = SessionViewModel;
	/* a branch, no replay measured yet: no speed, no time */
	CHECK_TEXT(S::seekQuestion(true, true, 0, 1099041, 0, 1099041, 60, 1099041 / 60.0),
		"This branch has no state that can be loaded, so loading it replays its movie from frame 0 to frame 1,099,041. That is "
		"1,099,041 frames in all.\n\nLoad it now?");
	/* a branch, replays measured at 454 frames a second: 1,099,041 / 454 = 2,420.8 s */
	CHECK_TEXT(S::seekQuestion(true, true, 454, 1099041, 0, 1099041, 454, 1099041 / 454.0),
		"This branch has no state that can be loaded, so loading it replays its movie from frame 0 to frame 1,099,041. That is "
		"1,099,041 frames in all. At 454 fps that takes about 40m 21s.\n\nLoad it now?");
	/* one frame */
	CHECK_TEXT(S::seekQuestion(true, true, 0, 501, 500, 1, 60, 1 / 60.0),
		"This branch has no state that can be loaded, so loading it replays its movie from frame 500 to frame 501. That is 1 "
		"frame in all.\n\nLoad it now?");
	/* a seek with Turbo seek, no replay measured: the same */
	CHECK_TEXT(S::seekQuestion(false, true, 0, 100000, 3100, 96900, 60, 96900 / 60.0),
		"Going to frame 100,000 replays 96,900 frames from frame 3,100, as nothing nearer to it is kept.\n\nGo there now?");
	/* with replays measured at 2,000 a second: 96,900 / 2,000 = 48.45 s */
	CHECK_TEXT(S::seekQuestion(false, true, 2000, 100000, 3100, 96900, 2000, 96900 / 2000.0),
		"Going to frame 100,000 replays 96,900 frames from frame 3,100, as nothing nearer to it is kept. At 2,000 fps that takes "
		"about 48s.\n\nGo there now?");
	/* played, Turbo seek off: at the speed asked for, replays measured or not, with the note:
	 * 6,000 frames at 60 a second are 100 s, at 1,000 a second 6 s */
	CHECK_TEXT(S::seekQuestion(false, false, 0, 106000, 100000, 6000, 60, 6000 / 60.0),
		"Going to frame 106,000 replays 6,000 frames from frame 100,000, as nothing nearer to it is kept. At 60 fps that takes "
		"about 1m 40s.\n\nTurbo seek is off. With Turbo seek on (in TAStudio's Playback box), a seek like this is much faster, "
		"as no frame is drawn on the way.\n\nGo there now?");
	CHECK_TEXT(S::seekQuestion(false, false, 1000, 106000, 100000, 6000, 60, 6000 / 60.0),
		"Going to frame 106,000 replays 6,000 frames from frame 100,000, as nothing nearer to it is kept. At 60 fps that takes "
		"about 1m 40s.\n\nTurbo seek is off. With Turbo seek on (in TAStudio's Playback box), this seek would take about 6s, as "
		"no frame is drawn on the way.\n\nGo there now?");
}

/* What the window remembers: a property kept by its name comes back in the
 * next run; a file that does not read is set aside, not written over */
void configStore()
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-config-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	const std::string file = (dir / "settings.json").string();
	ManualDispatcher d;
	/* a switch read before anything is made: what the file says, else the default */
	CHECK(ConfigStore::switchIn(file, "customize.singleInstance", true) && !ConfigStore::switchIn(file, "customize.singleInstance", false));
	{
		ConfigStore store(file);
		Sample vm(d);
		store.keep(vm, "count");
		vm.count.set(42);
		CHECK(store.problem().empty() && fs::exists(file));
	}
	{
		std::ofstream(file + ".switches") << R"({"customize.singleInstance": true, "customize.gameCubeAdapter": false, "count": 3})";
		CHECK(ConfigStore::switchIn(file + ".switches", "customize.singleInstance", false));
		CHECK(!ConfigStore::switchIn(file + ".switches", "customize.gameCubeAdapter", true));
		/* not a switch: the default */
		CHECK(ConfigStore::switchIn(file + ".switches", "count", true) && !ConfigStore::switchIn(file + ".switches", "missing", false));
	}
	{
		ConfigStore store(file);
		Sample vm(d);
		store.keep(vm, "count");
		CHECK(vm.count.get() == 42);
		/* Chimera's Save Config As and Load Config From, through the config menu's view model */
		ConfigFilesViewModel menu(d, store);
		std::string error;
		const std::string copy = (dir / "copies" / "mine.json").string();
		CHECK(menu.run("saveAs", {copy}, error).has_value() && menu.status.get() == "Settings saved as " + copy);
		vm.count.set(7);
		CHECK(menu.run("loadFrom", {copy}, error) == Value(int64_t{1}) && vm.count.get() == 42);
		/* and so kept as this window's own */
		{
			std::ifstream in(file, std::ios::binary);
			const std::string kept((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			CHECK(kept.find("\"sample.count\": 42") != std::string::npos);
		}
		/* the file changed by someone else: Load Config reads it again */
		std::ofstream(file, std::ios::binary | std::ios::trunc) << R"({"sample.count": 5})";
		CHECK(menu.run("load", {}, error) == Value(int64_t{1}) && vm.count.get() == 5);
		std::ofstream(dir / "bad.json") << "[1, 2]";
		CHECK(!menu.run("loadFrom", {(dir / "bad.json").string()}, error) && error.rfind((dir / "bad.json").string() + " is not a settings file", 0) == 0);
		CHECK(!menu.run("loadFrom", {(dir / "none.json").string()}, error) && error == "cannot read " + (dir / "none.json").string());
		CHECK_TEXT(store.problem(), "");
		CHECK(menu.run("save", {}, error) == Value(file) && menu.status.get() == "Settings saved in " + file);
	}
	std::ofstream(file, std::ios::binary | std::ios::trunc) << "{ not json";
	{
		ConfigStore store(file);
		CHECK(!store.problem().empty() && fs::exists(file + ".unreadable") && !fs::exists(file));
	}
	removeTree(dir);
}

/* The tools an agent may use (issue 732): turned off one by one, by area or
 * all at once in Tools > MCP Server..., given to the engine at once, and kept
 * in the window's settings as the list of those turned off, which the next
 * run gives the engine again. */
namespace {
/* the engine's word on whether a tool is on: 1 on, 0 off, -1 no such tool */
int engineHasOn(const std::string &name)
{
	json::Json list;
	std::string error;
	if (!json::parse(ce_mcp_tools(), list, error)) return -1;
	for (const json::Json &t : list.items)
	{
		const json::Json *n = t.find("name"), *on = t.find("on");
		if (n != nullptr && n->text == name) return on != nullptr && on->boolean ? 1 : 0;
	}
	return -1;
}
} // namespace

void mcpTools()
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-mcp-tools-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	const std::string file = (dir / "settings.json").string();
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	std::string error;
	ce_mcp_tools_off("");
	{
		ConfigStore store(file);
		McpViewModel mcp(d, session, roll, branches);
		store.keep(mcp, "toolsOff");
		RowModel *rows = nullptr;
		for (const auto &r : mcp.rowLists())
			if (r.name == "tools") rows = r.model;
		CHECK(rows != nullptr);
		if (rows == nullptr) return;
		/* every tool on at first, the first area's heading first */
		CHECK(mcp.toolsOff.get().empty() && engineHasOn("run_lua") == 1);
		CHECK(rows->cell(0, 0) == Value(std::string("group")) && rows->cell(0, 1) == Value(std::string("status")));
		int64_t tools = 0;
		for (int64_t i = 0; i < rows->rowCount(); i++)
		{
			if (rows->cell(i, 0) == Value(std::string("tool"))) tools++;
			/* no tool is left in no area */
			CHECK(rows->cell(i, 1) != Value(std::string("other")));
		}
		CHECK(tools > 50);
		CHECK_TEXT(mcp.toolsText.get(), "Tools the agent may use: " + std::to_string(tools) + " of " + std::to_string(tools) + ".");
		const auto groupRow = [&](const std::string &group) {
			for (int64_t i = 0; i < rows->rowCount(); i++)
				if (rows->cell(i, 0) == Value(std::string("group")) && rows->cell(i, 1) == Value(group)) return i;
			return int64_t{-1};
		};
		/* one tool off: the engine has it off at once, and its area is partly on */
		CHECK(mcp.run("setTool", {std::string("run_lua"), false}, error).has_value());
		CHECK_TEXT(mcp.toolsOff.get(), "run_lua");
		CHECK(engineHasOn("run_lua") == 0 && engineHasOn("lua_console") == 1);
		const int64_t lua = groupRow("lua");
		CHECK(lua >= 0 && rows->cell(lua, 4) == Value(false) && rows->cell(lua, 5) == Value(true));
		CHECK_TEXT(mcp.toolsText.get(), "Tools the agent may use: " + std::to_string(tools - 1) + " of " + std::to_string(tools) + ".");
		/* an area off, then on: the tool turned off by itself stays off */
		CHECK(mcp.run("setGroup", {std::string("memory"), false}, error).has_value());
		CHECK(engineHasOn("write_memory") == 0 && engineHasOn("read_memory") == 0 && engineHasOn("status") == 1);
		const int64_t memory = groupRow("memory");
		CHECK(memory >= 0 && rows->cell(memory, 4) == Value(false) && rows->cell(memory, 5) == Value(false));
		CHECK(mcp.run("setGroup", {std::string("memory"), true}, error).has_value());
		CHECK(engineHasOn("write_memory") == 1 && engineHasOn("run_lua") == 0);
		/* all off, all on */
		CHECK(mcp.run("setAll", {false}, error).has_value());
		CHECK(engineHasOn("status") == 0 && engineHasOn("set_input") == 0);
		CHECK_TEXT(mcp.toolsText.get(), "Tools the agent may use: 0 of " + std::to_string(tools) + ".");
		CHECK(mcp.run("setAll", {true}, error).has_value() && mcp.toolsOff.get().empty() && engineHasOn("status") == 1);
		CHECK(mcp.run("setTool", {std::string("trace_cpu"), false}, error).has_value());
		CHECK(mcp.run("setTool", {std::string("run_lua"), false}, error).has_value());
		CHECK_TEXT(mcp.toolsOff.get(), "run_lua,trace_cpu");
	}
	/* the next run: the engine knows nothing yet, the settings give it the list */
	ce_mcp_tools_off("");
	CHECK(engineHasOn("run_lua") == 1);
	{
		std::ifstream in(file, std::ios::binary);
		const std::string kept((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		CHECK(kept.find("\"mcp.toolsOff\": \"run_lua,trace_cpu\"") != std::string::npos);
	}
	{
		ConfigStore store(file);
		McpViewModel mcp(d, session, roll, branches);
		store.keep(mcp, "toolsOff");
		CHECK_TEXT(mcp.toolsOff.get(), "run_lua,trace_cpu");
		CHECK(engineHasOn("run_lua") == 0 && engineHasOn("trace_cpu") == 0 && engineHasOn("status") == 1);
		/* a name this Chimera has no tool of (one a later version took away)
		 * is kept, and turns nothing off */
		mcp.toolsOff.set("a_gone_tool,run_lua");
		CHECK(engineHasOn("run_lua") == 0 && engineHasOn("trace_cpu") == 1);
		CHECK(mcp.run("setTool", {std::string("run_lua"), true}, error).has_value());
		CHECK_TEXT(mcp.toolsOff.get(), "a_gone_tool");
		CHECK(engineHasOn("run_lua") == 1);
	}
	ce_mcp_tools_off("");
	removeTree(dir);
}

/* the names client.getconfig gives the window's settings: each once, and
 * Lua's list a line each */
void configNamesList()
{
	std::vector<std::string> names;
	for (const ConfigName &s : configNames()) names.push_back(s.name);
	std::sort(names.begin(), names.end());
	CHECK(std::adjacent_find(names.begin(), names.end()) == names.end() && names.size() == 118);
	const std::string forLua = configNamesText();
	CHECK(std::count(forLua.begin(), forLua.end(), '\n') == 118);
}

void bindings()
{
	const std::string json = R"({
		"_comment": ["x"],
		"AllTrollers": {
			"Other Pad": { "P1 Up": "W" },
			"Synth Controller": { "P1 Up": "Up, J1 POV0U", "P1 A": "X", "P1 B": "Z, X", "P2 A": "Q" }
		}
	})";
	Bindings b;
	std::string error;
	CHECK(b.parse(json, {"P1 Up", "P1 A", "P1 B"}, error));
	CHECK(b.buttonsOf("Up").size() == 1 && b.buttonsOf("Up")[0] == 0);
	CHECK(b.buttonsOf("J1 POV0U").size() == 1);
	CHECK(b.buttonsOf("X").size() == 2); /* X holds A and B */
	CHECK(b.buttonsOf("W").empty());      /* the section that names fewer buttons is not taken */
	CHECK(b.buttonsOf("Q").empty());      /* a button the machine does not have */
	CHECK(!b.parse("{\"a\": [1, 2", {"P1 Up"}, error) && !error.empty());
	/* the autofire keys are their own group; the buttons are only AllTrollers' */
	const std::string groups = R"({
		"AllTrollers": { "Synth Controller": { "P1 A": "X" } },
		"AllTrollersAutoFire": { "Synth Controller": { "P1 A": "Q" } },
		"AllTrollersAnalog": { "Synth Controller": {
			"P1 Dial": { "Value": "X1 LeftThumbX Axis", "Mult": -0.5, "Deadzone": 0.2, "ButtonBindPositive": "L", "ButtonBindNegative": null } } }
	})";
	/* machines of one package with the same button names: the machine's own
	 * controller's section, as Chimera's, not the first that names as many */
	const std::string twoMachines = R"({
		"AllTrollers": { "Atari 7800 Controls": { "P1 Up": "Up", "Pause": "F3, X1 RightShoulder" },
		                 "Amstrad GX4000 Controls": { "P1 Up": "Up", "Pause": "F3, X1 Start" } },
		"AllTrollersAnalog": { "Atari 7800 Controls": { "P1 Dial": { "Value": "X1 LeftThumbX Axis" } },
		                       "Amstrad GX4000 Controls": { "P1 Dial": { "Value": "X1 RightThumbX Axis" } } }
	})";
	Bindings own;
	CHECK(own.parse(twoMachines, {"P1 Up", "Pause"}, "AllTrollers", error, "Amstrad GX4000 Controls") &&
		  own.buttonsOf("X1 Start").size() == 1 && own.buttonsOf("X1 RightShoulder").empty());
	CHECK(parseAnalogBinds(twoMachines, {"P1 Dial"}, error, "Amstrad GX4000 Controls")[0].value == "X1 RightThumbX Axis");
	/* a controller the file has no section for: the one that names most of its buttons */
	CHECK(own.parse(twoMachines, {"P1 Up", "Pause"}, "AllTrollers", error, "Another Controller") && own.buttonsOf("X1 RightShoulder").size() == 1);
	Bindings fire;
	CHECK(b.parse(groups, {"P1 A"}, error) && b.buttonsOf("X").size() == 1 && b.buttonsOf("Q").empty());
	CHECK(fire.parse(groups, {"P1 A"}, "AllTrollersAutoFire", error) && fire.buttonsOf("Q").size() == 1 && fire.buttonsOf("X").empty());
	/* the analog bindings, by the machine's analog controls; one the file does not name is unbound */
	const std::vector<AnalogBind> analog = parseAnalogBinds(groups, {"P1 Dial", "P1 Wheel"}, error);
	CHECK(analog.size() == 2 && analog[0].value == "X1 LeftThumbX Axis" && analog[0].mult == -0.5 && analog[0].deadzone == 0.2 &&
		  analog[0].positive == "L" && analog[0].negative.empty() && analog[1].empty() && analog[1].mult == 1.0 && analog[1].deadzone == 0.1);
	AnalogBind back;
	CHECK(analogBindFrom(analogBindJson(analog[0]), back) && back.value == analog[0].value && back.mult == -0.5 && back.positive == "L");
	/* Chimera's arithmetic: a key to an end, the axis past the dead zone and scaled back up, around the rest value, kept in range */
	bool active = false;
	AnalogBind dial;
	dial.mult = 1.0;
	dial.deadzone = 0.0;
	CHECK(analogValue(dial, 0, true, false, 0, 255, 128, active) == 255 && active);
	CHECK(analogValue(dial, 0, false, true, 0, 255, 128, active) == 0 && active);
	CHECK(analogValue(dial, 5000, false, false, 0, 255, 128, active) == 192 && active);
	dial.deadzone = 0.1;
	CHECK(analogValue(dial, 900, false, false, -100, 100, 0, active) == 0 && !active);
	CHECK(analogValue(dial, -5000, false, false, -100, 100, 0, active) == -44 && active);
}

/* Chimera's Key Priority, for a key that is a hotkey and a button: both
 * act, the button wins, or the hotkey wins - each giving way only for a
 * key the other side has; and its hotkey's cycle */
void keyPriority()
{
	auto route = [](int64_t p, bool hotkey, bool control) {
		const HotkeysViewModel::Route r = HotkeysViewModel::route(p, hotkey, control);
		return std::string(r.hotkey ? "H" : "-") + (r.control ? "C" : "-");
	};
	/* both: each side gets it */
	CHECK(route(0, true, true) == "HC" && route(0, true, false) == "HC" && route(0, false, true) == "HC");
	/* buttons first: a button's key is not a hotkey's; any other key still is */
	CHECK(route(1, true, true) == "-C" && route(1, true, false) == "HC" && route(1, false, true) == "-C");
	/* hotkeys first: a hotkey's key is not a button's; any other key still is */
	CHECK(route(2, true, true) == "H-" && route(2, false, true) == "HC" && route(2, true, false) == "H-");
	/* a combination: a hotkey bound to it, or a button's key, takes it from the window's shortcuts and menu
	 * letters (issue 405); a button's key with Ctrl held is the window's shortcut (TAStudio's Ctrl+C, issue 453) */
	for (int64_t p : {0, 1, 2})
	{
		CHECK(HotkeysViewModel::takesCombination(p, true, false, false) && HotkeysViewModel::takesCombination(p, true, false, true));
		CHECK(HotkeysViewModel::takesCombination(p, false, true, false) && !HotkeysViewModel::takesCombination(p, false, true, true));
		CHECK(!HotkeysViewModel::takesCombination(p, false, false, false) && !HotkeysViewModel::takesCombination(p, false, false, true));
	}
	ManualDispatcher d;
	HotkeysViewModel hotkeys(d);
	hotkeys.add("General", "Pause", "Pause", [](bool) {});
	CHECK(hotkeys.boundTo("Pause") && !hotkeys.boundTo("X"));
	std::string error;
	CHECK(hotkeys.run("cycleKeyPriority", {}, error) == Value(int64_t{1}) && hotkeys.status.get() == "Key priority set to Input over Hotkey");
	CHECK(hotkeys.run("cycleKeyPriority", {}, error) == Value(int64_t{2}) && hotkeys.status.get() == "Key priority set to Hotkey over Input");
	CHECK(hotkeys.run("cycleKeyPriority", {}, error) == Value(int64_t{0}) && hotkeys.status.get() == "Key priority set to Both Hotkey and Input");
	hotkeys.noMixedPriority.set(true);
	hotkeys.keyPriority.set(2);
	CHECK(hotkeys.run("cycleKeyPriority", {}, error) == Value(int64_t{1}));
}

/* a gamepad input bound to a hotkey runs it as a key does (issue 466): its
 * press sent once until it is let go, and Key Priority giving it to the
 * hotkey, the machine's button or both; and a pad's names told from keys */
void padHotkeys()
{
	const std::set<std::string> hotkeys = {"X1 RightTrigger", "X1 A"};
	const auto isControl = [](const std::string &n) { return n == "X1 A" || n == "X1 B"; };
	std::set<std::string> sent;
	auto route = [&](std::vector<std::string> held, int64_t priority) {
		const SessionViewModel::PadRoute r = SessionViewModel::routePads(held, sent, hotkeys, priority, isControl);
		std::string out;
		for (const auto &[name, down] : r.hotkeys) out += (down ? "+" : "-") + name + ";";
		out += "|";
		for (const std::string &name : r.machine) out += name + ";";
		return out;
	};
	/* both: the hotkey's input to the hotkey, the button's to the machine */
	CHECK(route({"X1 RightTrigger", "X1 B"}, 0) == "+X1 RightTrigger;|X1 RightTrigger;X1 B;");
	/* held on: not pressed again; let go: let go once */
	CHECK(route({"X1 RightTrigger"}, 0) == "|X1 RightTrigger;");
	CHECK(route({}, 0) == "-X1 RightTrigger;|");
	CHECK(route({}, 0) == "|");
	/* an input both a hotkey's and a button's: both get it, the button alone, or the hotkey alone */
	CHECK(route({"X1 A"}, 0) == "+X1 A;|X1 A;" && route({}, 0) == "-X1 A;|");
	CHECK(route({"X1 A"}, 1) == "|X1 A;" && route({}, 1) == "|");
	CHECK(route({"X1 A"}, 2) == "+X1 A;|" && route({}, 2) == "-X1 A;|");
	CHECK(Gamepads::isPadInput("X1 A") && Gamepads::isPadInput("J12 POV0U") && Gamepads::isPadInput("X2 LStickUp"));
	CHECK(!Gamepads::isPadInput("X") && !Gamepads::isPadInput("X1") && !Gamepads::isPadInput("Shift+X1 A") &&
		!Gamepads::isPadInput("XA B") && !Gamepads::isPadInput("F1") && !Gamepads::isPadInput("WMouse L"));
}

/* Customize's Merge L+R modifier keys: when it changes, Chimera's rewrite
 * of the keys bound turns each side's name into the kind's, or the kind's
 * into the left's, in every key of a list and part of a combination, for
 * the hotkeys and every core's controls remembered */
void modifierRewrite()
{
	const auto merge = CustomizeViewModel::modifierKeys(true), separate = CustomizeViewModel::modifierKeys(false);
	CHECK(replaceKeyNames("LeftShift", merge) == "Shift");
	/* both sides one: once; the spaces as they were */
	CHECK(replaceKeyNames("Shift, LeftShift, RightShift, Z", merge) == "Shift, Z");
	CHECK(replaceKeyNames("LeftCtrl+S,RightAlt+X1 A", merge) == "Ctrl+S,Alt+X1 A");
	CHECK(replaceKeyNames("Shift+F1", separate) == "LeftShift+F1");
	CHECK(replaceKeyNames("Ctrl+Alt+Shift+X, Z", separate) == "LeftCtrl+LeftAlt+LeftShift+X, Z");
	CHECK(replaceKeyNames("LeftWin, J1 B1", merge) == "LeftWin, J1 B1");
	CHECK(replaceKeyNames("", merge).empty());
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	CustomizeViewModel customize(d, session);
	CHECK(customize.mergeModifiers.get() && !customize.alternateLayouts.get());
	std::string error;
	const Value names = customize.run("modifierKeys", {Value(false)}, error).value_or(Value());
	CHECK(error.empty() && names == Value(std::string(R"({"Alt": "LeftAlt", "Ctrl": "LeftCtrl", "Shift": "LeftShift"})")));
	/* the hotkeys: what differs from Chimera's is remembered */
	HotkeysViewModel hotkeys(d);
	hotkeys.add("Save States", "Save State 1", "Shift+F1", [](bool) {});
	hotkeys.add("General", "Pause", "Pause", [](bool) {});
	hotkeys.run("replaceKeys", {names}, error);
	CHECK(error.empty() && hotkeys.saved.get() == R"({"Save State 1": "LeftShift+F1"})");
	CHECK(hotkeys.boundTo("LeftShift+F1") && !hotkeys.boundTo("Shift+F1"));
	const Value merging = customize.run("modifierKeys", {Value(true)}, error).value_or(Value());
	hotkeys.run("replaceKeys", {merging}, error);
	CHECK(error.empty() && hotkeys.saved.get() == "{}" && hotkeys.boundTo("Shift+F1"));
	/* the ROM hotkeys became the project's (owner, 2026-10-26): a binding
	 * saved under an old name is the new hotkey's */
	{
		HotkeysViewModel renamed(d);
		renamed.add("General", "Open Project", "Ctrl+O", [](bool) {});
		renamed.add("General", "Load Last Project", "", [](bool) {});
		renamed.saved.set(R"({"Open ROM": "Ctrl+P", "Load Last ROM": "F11"})");
		CHECK(renamed.boundTo("Ctrl+P") && !renamed.boundTo("Ctrl+O") && renamed.boundTo("F11"));
	}
	/* the window's copy opened, a key pressed, the copy let go: the rows
	 * change in place, not made again, which cost the window over a
	 * second each time (issue 388); an action added makes them again */
	{
		RowModel *rows = nullptr;
		for (const auto &r : hotkeys.rowLists())
			if (r.name == "hotkeys") rows = r.model;
		CHECK(rows != nullptr && rows->rowCount() == 2);
		int resets = 0, changes = 0;
		auto resetWatch = rows->reset.connect([&] { resets++; });
		auto changeWatch = rows->changed.connect([&](int64_t first, int64_t last) { changes += first == 0 && last == 1; });
		hotkeys.run("edit", {}, error);
		hotkeys.run("press", {std::string("Pause"), std::string("P")}, error);
		hotkeys.run("cancel", {}, error);
		CHECK(error.empty() && resets == 0 && changes == 3);
		hotkeys.add("General", "Rewind", "Shift+R", [](bool) {});
		CHECK(resets == 1 && rows->rowCount() == 3);
	}
	/* every core's controls remembered, with no machine open */
	ControlsViewModel controls(d, session);
	controls.saved.set(R"({"Synth":{"P1 A":"LeftShift, Z"},"Other":{"P1 B":"RightCtrl+X"}})");
	controls.savedAutofire.set(R"({"Synth":{"P1 A":"RightShift"}})");
	controls.savedAnalog.set(R"({"Synth":{"P1 Stick X":{"Value":"","Mult":1.0,"Deadzone":0.1,"ButtonBindPositive":"RightAlt","ButtonBindNegative":"Left"}}})");
	controls.run("replaceKeys", {merging}, error);
	CHECK(error.empty());
	CHECK(controls.saved.get() == R"({"Synth": {"P1 A": "Shift, Z"}, "Other": {"P1 B": "Ctrl+X"}})");
	CHECK(controls.savedAutofire.get() == R"({"Synth": {"P1 A": "Shift"}})");
	CHECK(controls.savedAnalog.get().find(R"("ButtonBindPositive": "Alt", "ButtonBindNegative": "Left")") != std::string::npos);
	controls.run("replaceKeys", {Value(std::string("[1]"))}, error);
	CHECK(!error.empty());
}

/* Chimera's Messages window: each thing over the picture at a corner and a
 * distance, Chimera's places at first; the four colours; how long a
 * message stays; a remembered value missing a place gains it */
void messagesConfig()
{
	ManualDispatcher d;
	MessagesViewModel messages(d);
	std::string error;
	auto at = [&](const std::string &name) {
		json::Json all;
		std::string e;
		json::parse(messages.positions.get(), all, e);
		const json::Json *p = all.find(name);
		if (p == nullptr) return std::string("none");
		return p->find("x")->text + "," + p->find("y")->text + "," + p->find("anchor")->text;
	};
	CHECK(at("Fps") == "0,0,0" && at("Lag Counter") == "0,42,0" && at("Messages") == "0,0,2" && at("Autohold") == "0,0,1" &&
		at("Game Time") == "0,14,1" && at("Real Time") == "0,70,0" && at("Watches") == "0,84,0");
	CHECK(messages.run("setPosition", {std::string("Fps"), int64_t{4}, int64_t{6}, int64_t{3}}, error).has_value() && at("Fps") == "4,6,3");
	CHECK(!messages.run("setPosition", {std::string("Clock"), int64_t{0}, int64_t{0}, int64_t{0}}, error) &&
		error == "nothing called Clock is drawn over the picture");
	CHECK(!messages.run("setPosition", {std::string("Fps"), int64_t{0}, int64_t{0}, int64_t{4}}, error));
	CHECK(messages.run("setColor", {std::string("alert"), std::string("#00ff00")}, error).has_value() && messages.alertColor.get() == "#FF00FF00");
	CHECK(!messages.run("setColor", {std::string("alert"), std::string("green")}, error) && error == "GREEN is not a colour: #AARRGGBB or #RRGGBB");
	CHECK(!messages.run("setColor", {std::string("border"), std::string("#FF000000")}, error));
	messages.messageSeconds.set(30);
	CHECK(messages.messageSeconds.get() == 10);
	CHECK(messages.run("resetDefaults", {}, error).has_value() && at("Fps") == "0,0,0" && messages.alertColor.get() == "#FFFF0000" &&
		messages.messageSeconds.get() == 2);
	/* remembered before Game Time was a place: the rest kept, Game Time at Chimera's */
	messages.positions.set(R"({"Fps": {"x": 9, "y": 9, "anchor": 1}})");
	CHECK(at("Fps") == "9,9,1" && at("Game Time") == "0,14,1");
	/* Game Time is listed only while the open core has a game timer (issue 470); its place is kept either way */
	CHECK(messages.types.get().find("Game Time") == std::string::npos && messages.types.get().find("Real Time") != std::string::npos);
	messages.gameTimer.set(true);
	CHECK(messages.types.get().find("\"Autohold\", \"Game Time\", \"Real Time\"") != std::string::npos);
	messages.gameTimer.set(false);
	CHECK(messages.types.get().find("Game Time") == std::string::npos && at("Game Time") == "0,14,1");
}

/* Chimera's Display window: the picture's shape, bars or stretched, whole
 * steps, crop - worked out for a 128x120 picture the machine shows at 4:3 */
void displayFit()
{
	auto near = [](double a, double b) { return std::fabs(a - b) < 0.01; };
	auto same = [&](const DisplayFit::Rect &r, double x, double y, double w, double h) {
		return near(r.x, x) && near(r.y, y) && near(r.w, w) && near(r.h, h);
	};
	const double m160 = 160, m120 = 120;
	/* Chimera's prescaling: the user's whole step, then with smoothing the
	 * largest whole steps that fit where the picture is drawn */
	{
		DisplayFit p;
		p.aspectMode = 0;
		int x = 0, y = 0;
		p.prescaleSteps(256, 224, m160, m120, 800, 700, true, 8192, x, y);
		CHECK(x == 1 && y == 1);
		p.prescale = 2;
		p.prescaleSteps(256, 224, m160, m120, 800, 700, true, 8192, x, y);
		CHECK(x == 2 && y == 2);
		/* 800 x 700 holds 256 x 224 three times (768 x 672, letterboxed): 2 then 1 more */
		p.prescale = 1;
		p.autoPrescale = true;
		p.prescaleSteps(256, 224, m160, m120, 800, 700, true, 8192, x, y);
		CHECK(x == 3 && y == 3);
		/* not without smoothing */
		p.prescaleSteps(256, 224, m160, m120, 800, 700, false, 8192, x, y);
		CHECK(x == 1 && y == 1);
		/* stretched: each side its own */
		p.letterbox = false;
		p.prescaleSteps(256, 224, m160, m120, 1100, 500, true, 8192, x, y);
		CHECK(x == 4 && y == 2);
		/* a step that would pass the largest side is taken back */
		p.letterbox = true;
		p.autoPrescale = false;
		p.prescale = 16;
		p.prescaleSteps(1024, 512, m160, m120, 800, 700, true, 8192, x, y);
		CHECK(x == 8 && y == 8);
		/* the crop is not grown into: the part shown is what fits */
		p.prescale = 1;
		p.autoPrescale = true;
		p.cropLeft = 64;
		p.cropRight = 64;
		p.prescaleSteps(256, 224, m160, m120, 800, 700, true, 8192, x, y);
		CHECK(x == 3 && y == 3);
	}
	DisplayFit f;
	double w = 0, h = 0;
	/* the machine's shape: 160x120 at 1x, kept with bars */
	f.naturalSize(128, 120, m160, m120, w, h);
	CHECK(near(w, 160) && near(h, 120));
	CHECK(same(f.place(128, 120, m160, m120, 400, 300), 0, 0, 400, 300));
	CHECK(same(f.place(128, 120, m160, m120, 500, 300), 50, 0, 400, 300));
	/* whole steps only: twice, not two and a half */
	f.integerScale = true;
	CHECK(same(f.place(128, 120, m160, m120, 500, 300), 90, 30, 320, 240));
	/* smaller than 1x: shrunk freely */
	CHECK(same(f.place(128, 120, m160, m120, 80, 60), 0, 0, 80, 60));
	f.integerScale = false;
	/* stretched to the area; by whole steps of each side when asked */
	f.letterbox = false;
	CHECK(same(f.place(128, 120, m160, m120, 500, 300), 0, 0, 500, 300));
	f.integerScale = true;
	CHECK(same(f.place(128, 120, m160, m120, 500, 300), 10, 30, 480, 240));
	f.integerScale = false;
	f.letterbox = true;
	/* raw pixels, a size, a ratio */
	f.aspectMode = 0;
	f.naturalSize(128, 120, m160, m120, w, h);
	CHECK(near(w, 128) && near(h, 120));
	f.aspectMode = 2;
	f.customWidth = 256;
	f.customHeight = 224;
	f.naturalSize(128, 120, m160, m120, w, h);
	CHECK(near(w, 256) && near(h, 224));
	f.aspectMode = 3;
	f.ratioX = 16;
	f.ratioY = 9;
	f.naturalSize(128, 120, m160, m120, w, h);
	CHECK(near(w, 120 * 16.0 / 9.0) && near(h, 120));
	/* the size the machine says, not only its shape: a 640x400 picture
	 * declared 640x480 is 640x480 at 1x, as Chimera's (issue 414) */
	f.aspectMode = 1;
	f.naturalSize(640, 400, 640, 480, w, h);
	CHECK(near(w, 640) && near(h, 480));
	/* a crop: those pixels gone, the shape of what is left */
	f.aspectMode = 1;
	f.cropLeft = 16;
	f.cropTop = 16;
	const DisplayFit::Rect from = f.source(128, 120);
	CHECK(same(from, 16, 16, 112, 104));
	f.naturalSize(128, 120, m160, m120, w, h);
	CHECK(near(w, 140) && near(h, 104));
	/* a crop that would leave nothing leaves the picture whole */
	f.cropRight = 120;
	CHECK(same(f.source(128, 120), 0, 0, 128, 120));
	/* a screenshot is the whole picture in the shape it is shown in, one side
	 * kept and the other grown, so no pixel is lost (issue 697): MAME's Amstrad
	 * CPC draws 768x272 for a 4:3 screen, 363x272 at 1x, and was saved 768x272 */
	{
		DisplayFit s;
		int sw = 0, sh = 0;
		const auto shot = [&](int w0, int h0, double shownW, double shownH) { s.shotSize(w0, h0, shownW, shownH, sw, sh); };
		shot(768, 272, 272 * 4.0 / 3.0, 272);
		CHECK(sw == 768 && sh == 576);
		/* wider when that is the side to grow */
		shot(128, 120, m160, m120);
		CHECK(sw == 160 && sh == 120);
		/* its own shape: its own size, whatever size it is shown at */
		shot(256, 240, 256, 240);
		CHECK(sw == 256 && sh == 240);
		shot(256, 240, 0, 0);
		CHECK(sw == 256 && sh == 240);
		shot(128, 120, 256, 240);
		CHECK(sw == 128 && sh == 120);
		/* drawn at three times the size it is shown at: none of it is lost */
		shot(1920, 1440, 640, 480);
		CHECK(sw == 1920 && sh == 1440);
		/* the Display window's choices: raw pixels, a size, a ratio */
		s.aspectMode = 0;
		shot(768, 272, 272 * 4.0 / 3.0, 272);
		CHECK(sw == 768 && sh == 272);
		s.aspectMode = 2;
		s.customWidth = 320;
		s.customHeight = 200;
		shot(768, 272, 272 * 4.0 / 3.0, 272);
		CHECK(sw == 768 && sh == 480);
		s.aspectMode = 3;
		s.ratioX = 16;
		s.ratioY = 9;
		shot(768, 272, 272 * 4.0 / 3.0, 272);
		CHECK(sw == 768 && sh == 432);
		/* a crop is the window's: the screenshot keeps the whole picture */
		s.aspectMode = 1;
		s.cropLeft = 16;
		s.cropBottom = 8;
		shot(768, 272, 272 * 4.0 / 3.0, 272);
		CHECK(sw == 768 && sh == 576);
	}
	/* Chimera's extra paddings: the game's around the picture in its pixels,
	 * the surface scripts draw on that much larger; the client's free room in
	 * the window's pixels around it all */
	{
		DisplayFit p;
		p.aspectMode = 0;
		p.padLeft = 40;
		p.padRight = 60;
		p.padBottom = 20;
		p.surfaceSize(128, 120, m160, m120, w, h);
		CHECK(near(w, 228) && near(h, 140));
		CHECK(same(p.surface(128, 120, m160, m120, 456, 280), 0, 0, 456, 280));
		CHECK(same(p.place(128, 120, m160, m120, 456, 280), 80, 0, 256, 240));
		p.clientLeft = 10;
		p.clientTop = 6;
		p.clientRight = 10;
		p.clientBottom = 14;
		CHECK(same(p.surface(128, 120, m160, m120, 476, 300), 10, 6, 456, 280));
		CHECK(same(p.place(128, 120, m160, m120, 476, 300), 90, 6, 256, 240));
		/* a crop with them: the surface starts where the crop does */
		p.cropLeft = 8;
		p.surfaceSize(128, 120, m160, m120, w, h);
		CHECK(near(w, 220) && near(h, 140));
	}
	/* the view model's values, kept in range */
	ManualDispatcher d;
	DisplayViewModel display(d);
	/* what is drawn over the picture grows with the window at first, and a
	 * script or the Display window can turn that off (issue 401) */
	{
		std::string error;
		CHECK(display.get("osdFollowsWindow") && *display.get("osdFollowsWindow") == Value(true));
		CHECK(display.set("osdFollowsWindow", false, error) && !display.osdFollowsWindow.get());
		display.osdFollowsWindow.set(true);
	}
	display.aspectMode.set(9);
	display.customWidth.set(-5);
	CHECK(display.fit().aspectMode == 3 && display.fit().customWidth == 0 && display.fit().letterbox);
	{
		std::string error;
		CHECK(display.run("setPadding", {std::string("game"), int64_t{1}, int64_t{2}, int64_t{3}, int64_t{4}}, error).has_value());
		CHECK(display.run("setPadding", {std::string("client"), int64_t{5}, int64_t{6}, int64_t{7}, int64_t{8}}, error).has_value());
		CHECK(display.fit().padLeft == 1 && display.fit().padBottom == 4 && display.fit().clientLeft == 5 && display.fit().clientBottom == 8);
		CHECK(!display.run("setPadding", {std::string("emu"), int64_t{1}, int64_t{2}, int64_t{3}, int64_t{4}}, error));
	}
	/* Window Size, as Chimera's: each core's scale (by its id), 2 at first, 1 to 10, kept; the window follows the picture */
	{
		std::string error;
		CHECK(display.resizeWithPicture.get() && display.scaleFor("flycast") == 2);
		CHECK(display.run("setScaleFor", {std::string("flycast"), int64_t{3}}, error) == Value(int64_t{3}));
		CHECK(display.run("setScaleFor", {std::string("pcsx2"), int64_t{14}}, error) == Value(int64_t{10}));
		CHECK(display.scaleFor("flycast") == 3 && display.scaleFor("pcsx2") == 10 && display.scaleFor("gpgx") == 2);
		CHECK(display.run("setScaleFor", {std::string("flycast"), int64_t{0}}, error) == Value(int64_t{1}) && display.scaleFor("pcsx2") == 10);
	}
	/* the window's chrome starts as Chimera's: windowed with its menu, caption and thick frame; full
	 * screen bare, the pointer hidden when still; double click full screen; titles not static */
	CHECK(display.menuWindowed.get() && display.captionWindowed.get() && display.frameWindowed.get() == 2 &&
		  !display.menuFullscreen.get() && !display.statusBarFullscreen.get() && display.autohideMouseFullscreen.get() &&
		  display.allowDoubleClickFullscreen.get() && !display.stayOnTop.get() && !display.staticWindowTitles.get() &&
		  display.titleSuffix.get().empty());
	std::string error;
	CHECK(display.set("frameWindowed", Value(int64_t{0}), error) && display.frameWindowed.get() == 0);
}

/* Chimera's Paths window: folders relative to the base (the program's own
 * at first), changed ones remembered, a dialog opening in the nearest
 * folder that is there, the last game's folder for ROMs */
void pathsConfig()
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-paths-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "program" / "Lua");
	ManualDispatcher d;
	PathsViewModel paths(d);
	std::string error;
	int moved = 0;
	Connection watch = paths.moved.connect([&] { moved++; });
	paths.programFolder.set((dir / "program").string());
	CHECK(paths.resolve("Movie backups") == (dir / "program" / "Movies" / "backup").string());
	CHECK(paths.resolve("ROM") == (dir / "program").string());
	/* the themes the bundle ships are in its lower-case themes/ (owner, 2026-11-07) */
	CHECK(paths.resolve("Themes") == (dir / "program" / "themes").string());
	CHECK(paths.resolve("Nothing").empty());
	/* Watch and Debug Logs under Tools, as Chimera resolves them */
	CHECK(paths.resolve("Tools") == (dir / "program" / "Tools").string() && paths.resolve("Watch (.wch)") == (dir / "program" / "Tools").string() &&
		paths.resolve("Debug Logs") == (dir / "program" / "Tools").string());
	/* a base of the person's */
	paths.base.set((dir / "elsewhere").string());
	CHECK(paths.resolve("Lua") == (dir / "elsewhere" / "Lua").string());
	paths.base.set("");
	/* a path changed: absolute, or relative to the base; Chimera's again is no change */
	std::string got;
	CHECK(fromValue(paths.run("setPath", {std::string("Movies"), (dir / "runs").string()}, error).value_or(Value()), got) &&
		got == (dir / "runs").string());
	CHECK(paths.changed.get() == "{\"Movies\": " + json::quote((dir / "runs").string()) + "}");
	CHECK(paths.run("setPath", {std::string("Lua"), std::string("./Scripts")}, error).has_value() &&
		paths.resolve("Lua") == (dir / "program" / "Scripts").string());
	CHECK(paths.run("setPath", {std::string("Lua"), std::string("./Lua")}, error).has_value() && paths.changed.get().find("Lua") == std::string::npos);
	CHECK(!paths.run("setPath", {std::string("Saves"), std::string(".")}, error) && error == "no folder called Saves");
	CHECK(moved >= 5);
	/* the rows: as set, made absolute, whether Chimera's */
	RowModel *rows = paths.rowLists()[0].model;
	bool isDefault = true;
	std::string name, folder;
	for (int64_t i = 0; i < rows->rowCount(); i++)
	{
		fromValue(rows->cell(i, 0), name);
		if (name != "Movies") continue;
		fromValue(rows->cell(i, 2), folder);
		fromValue(rows->cell(i, 3), isDefault);
	}
	CHECK(folder == (dir / "runs").string() && !isDefault);
	/* Chimera's global list, in its order, the base first and temporary files last */
	fromValue(rows->cell(0, 0), name);
	CHECK(name == "Base" && rows->rowCount() == 15);
	fromValue(rows->cell(14, 0), name);
	CHECK(name == "Temp Files" && paths.resolve("Temp Files") == (dir / "program").string());
	/* Chimera's words in a path: the program's folder, the last game's, and anything else is the program's folder */
	CHECK(paths.run("setPath", {std::string("Lua"), std::string("%exe%/Scripts")}, error).has_value() &&
		paths.resolve("Lua") == (dir / "program" / "Scripts").string());
	paths.lastRomFolder.set((dir / "games").string());
	CHECK(paths.run("setPath", {std::string("Lua"), std::string("%rom%/lua")}, error).has_value() &&
		paths.resolve("Lua") == (dir / "games" / "lua").string());
	CHECK(paths.run("setPath", {std::string("Lua"), std::string("Scripts")}, error).has_value() && paths.resolve("Lua") == (dir / "program").string());
	CHECK(paths.run("setPath", {std::string("Lua"), std::string("%recent%")}, error).has_value() && !paths.resolve("Lua").empty());
	/* "..": the folder above the base, as Chimera's Special Commands say */
	CHECK(paths.run("setPath", {std::string("Lua"), std::string("../lua")}, error).has_value() && paths.resolve("Lua") == (dir / "lua").string());
	paths.run("setPath", {std::string("Lua"), std::string("")}, error);
	/* the base is a row too */
	CHECK(paths.run("setPath", {std::string("Base"), (dir / "elsewhere").string()}, error).has_value() &&
		paths.resolve("Movies") == (dir / "runs").string() && paths.resolve("Lua") == (dir / "elsewhere" / "Lua").string());
	paths.run("setPath", {std::string("Base"), std::string(".")}, error);
	CHECK(paths.base.get().empty());
	/* a core's id: its name in lower case, dashes for spaces, file-name characters out; never the version or the package's file name */
	{
		auto id = [](const char *name) { return std::string(ce_core_id_of(name)); };
		CHECK(id("Flycast") == "flycast" && id("Genesis Plus GX") == "genesis-plus-gx" && id("bsnes v115") == "bsnes-v115");
		CHECK(id("a/b:c") == "abc" && id("PCSX2") == "pcsx2" && id("Dolphin.") == "dolphin");
		CHECK(id("") == "core" && id(nullptr) == "core" && id("///") == "core");
	}
	/* no folder per system (issue 655): one Output folder, "./output" under the base, not made, and a folder of the core's id in it */
	CHECK(paths.resolve("Output") == (dir / "program" / "output").string() && !fs::exists(dir / "program" / "output"));
	CHECK(paths.outputFor("flycast") == (dir / "program" / "output" / "flycast").string() && !fs::exists(dir / "program" / "output"));
	CHECK(paths.outputFor("") == (dir / "program" / "output").string());
	/* a name that is not a folder's name cannot leave the Output folder */
	CHECK(paths.outputFor("..") == (dir / "program" / "output").string() && paths.outputFor("a/b:c") == (dir / "program" / "output" / "abc").string());
	/* asked for a file a core is about to write there (a core window's, Export Save Data's), the folder is made (issue 717) */
	CHECK(fromValue(paths.run("outputFor", {std::string("mesen")}, error).value_or(Value()), got) &&
		got == (dir / "program" / "output" / "mesen").string() && !fs::exists(dir / "program" / "output"));
	CHECK(fromValue(paths.run("outputFor", {std::string("mesen"), true}, error).value_or(Value()), got) &&
		got == (dir / "program" / "output" / "mesen").string() && fs::is_directory(dir / "program" / "output" / "mesen"));
	removeTree(dir / "program" / "output");
	CHECK(paths.rowLists()[0].model->columnCount() == 4 && paths.properties().size() == 5);
	/* the person can change it, as any folder; the base is where a relative one starts */
	CHECK(fromValue(paths.run("setPath", {std::string("Output"), (dir / "elsewhere").string()}, error).value_or(Value()), got) && got == (dir / "elsewhere").string());
	CHECK(paths.outputFor("pcsx2") == (dir / "elsewhere" / "pcsx2").string());
	paths.run("setPath", {std::string("Output"), std::string("./shots")}, error);
	CHECK(paths.outputFor("pcsx2") == (dir / "program" / "shots" / "pcsx2").string());
	paths.run("setPath", {std::string("Output"), std::string("")}, error);
	CHECK(paths.changed.get().find("Output") == std::string::npos && paths.outputFor("pcsx2") == (dir / "program" / "output" / "pcsx2").string());
	/* a folder picked, made relative to the base it is under, as Chimera's */
	CHECK(fromValue(paths.run("makeRelative", {(dir / "program" / "Lua").string()}, error).value_or(Value()), got) && got == "./Lua");
	CHECK(fromValue(paths.run("makeRelative", {(dir / "other").string()}, error).value_or(Value()), got) && got == (dir / "other").string());
	/* a dialog opens in the folder when it is there, else the nearest above it; nothing is made */
	CHECK(fromValue(paths.run("dialogFolder", {std::string("Lua")}, error).value_or(Value()), got) && got == (dir / "program" / "Lua").string());
	CHECK(fromValue(paths.run("dialogFolder", {std::string("Macros")}, error).value_or(Value()), got) && got == (dir / "program").string());
	CHECK(!fs::exists(dir / "program" / "Movies"));
	/* a folder a file is about to be saved in is made when asked: Save as Zip's report goes into Bug reports (issue 435) */
	CHECK(fromValue(paths.run("dialogFolder", {std::string("Bug reports"), true}, error).value_or(Value()), got) &&
		got == (dir / "program" / "Reports").string() && fs::is_directory(dir / "program" / "Reports"));
	/* ROMs: where the last game came from, while it is there and asked for */
	paths.lastRomFolder.set((dir / "program" / "Lua").string());
	CHECK(fromValue(paths.run("dialogFolder", {std::string("ROM")}, error).value_or(Value()), got) && got == (dir / "program" / "Lua").string());
	paths.recentForRoms.set(false);
	CHECK(fromValue(paths.run("dialogFolder", {std::string("ROM")}, error).value_or(Value()), got) && got == (dir / "program").string());
	/* a game picked in a dialog is where the last game came from (issue 402) */
	CHECK(paths.run("gameChosen", {(dir / "games" / "a game.nes").string()}, error).has_value() &&
		paths.lastRomFolder.get() == (dir / "games").string());
	/* the Media Maker's dialogs (issue 702): in the ROM folder when one is set in Paths, else in the folder that holds
	 * what was last picked in the dialog, else where a game's dialog opens */
	{
		fs::create_directories(dir / "games" / "Sonic");
		fs::create_directories(dir / "roms");
		auto browse = [&](const std::string &last) {
			std::string at;
			CHECK(fromValue(paths.run("browseFolder", {last}, error).value_or(Value()), at));
			return at;
		};
		paths.recentForRoms.set(true);
		CHECK(browse("") == (dir / "games").string());
		paths.recentForRoms.set(false);
		CHECK(browse("") == (dir / "program").string());
		CHECK(browse((dir / "games" / "Sonic").string()) == (dir / "games").string());
		CHECK(browse((dir / "games" / "Sonic" / "Sonic.iso").string()) == (dir / "games" / "Sonic").string());
		CHECK(browse((dir / "nowhere" / "Sonic").string()) == (dir / "program").string());
		CHECK(paths.run("setPath", {std::string("ROM"), (dir / "roms").string()}, error).has_value());
		CHECK(browse((dir / "games" / "Sonic").string()) == (dir / "roms").string() && browse("") == (dir / "roms").string());
		paths.recentForRoms.set(true);
		CHECK(browse("") == (dir / "roms").string());
		paths.recentForRoms.set(false);
		CHECK(paths.run("setPath", {std::string("ROM"), std::string("")}, error).has_value());
		CHECK(browse((dir / "games" / "Sonic").string()) == (dir / "games").string());
	}
	/* Temp Files: nothing while it is not set (the system's own folder), the folder when it is */
	CHECK(paths.tempFolder().empty());
	CHECK(paths.run("setPath", {std::string("Temp Files"), std::string("./tmp")}, error).has_value() &&
		paths.tempFolder() == (dir / "program" / "tmp").string());
	CHECK(paths.run("resetAll", {}, error).has_value() && paths.changed.get() == "{}" && paths.resolve("Movies") == (dir / "program" / "Movies").string());
	CHECK(paths.tempFolder().empty());
	removeTree(dir);
}

/* Chimera's Data Directory: a change recorded, carried out at the next
 * start, the data moved with it when asked; a folder holding other things
 * gets a Chimera folder of its own; into or out of itself is refused; a
 * name already in the new place stops the move and leaves the old whole */
void dataFolder()
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-data-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "data" / "projects" / "AB12");
	fs::create_directories(dir / "data" / "recovery" / "CD34");
	std::ofstream(dir / "data" / "projects" / "AB12" / "history.bin") << std::string(1000, 'h');
	std::ofstream(dir / "data" / "recovery" / "CD34" / "session.json") << "{}";
	fs::create_directories(dir / "docs");
	std::ofstream(dir / "docs" / "letter.txt") << "not Chimera's";
	ManualDispatcher d;
	DataFolderViewModel data(d);
	std::string error, said;
	data.standard.set((dir / "standard").string());
	data.current.set((dir / "data").string());
	CHECK(data_folder::holdsData((dir / "data").string()) && !data_folder::holdsData((dir / "docs").string()));
	CHECK(data_folder::targetFor((dir / "docs").string()) == (dir / "docs" / "chimera").string());
	CHECK(data_folder::targetFor((dir / "fresh").string()) == (dir / "fresh").string());
	/* what the window says of it, as Chimera writes sizes, and what a folder picked would be before anything is asked */
	CHECK(data_folder::bytesText(1000) == "1 KB" && data_folder::bytesText(3 * (int64_t{1} << 20)) == "3.0 MB" &&
		  data_folder::bytesText(int64_t{3} << 29) == "1.5 GB");
	CHECK(data.run("refresh", {}, error).has_value() && data.figures.get().rfind("1 KB in use here, ", 0) == 0 &&
		  data.figures.get().find(" free on its drive") != std::string::npos);
	{
		json::Json what;
		std::string text;
		CHECK(fromValue(data.run("inspect", {(dir / "docs").string()}, error).value_or(Value()), text) && json::parse(text, what, error) &&
			  what.find("target")->text == (dir / "docs" / "chimera").string() && what.find("choice")->text == "empty" && what.find("size")->text == "1 KB");
		CHECK(fromValue(data.run("inspect", {(dir / "data").string()}, error).value_or(Value()), text) && text.find("\"choice\": \"same\"") != std::string::npos);
		fs::create_directories(dir / "other" / "projects");
		CHECK(fromValue(data.run("inspect", {(dir / "other").string()}, error).value_or(Value()), text) && text.find("\"choice\": \"holdsData\"") != std::string::npos);
		CHECK(fromValue(data.run("inspect", {(dir / "data" / "inner").string()}, error).value_or(Value()), text) && text.find("\"choice\": \"nested\"") != std::string::npos);
	}
	/* into or out of itself, and where it already is */
	CHECK(!data.run("request", {(dir / "data" / "inner").string(), true}, error) && error.find("cannot move into or out of itself") != std::string::npos);
	CHECK(fromValue(data.run("request", {(dir / "data").string(), true}, error).value_or(Value()), said) && said == "same" && data.pending.get().empty());
	/* recorded only: nothing moves until the next start */
	CHECK(fromValue(data.run("request", {(dir / "fresh").string(), true}, error).value_or(Value()), said) && said == "empty");
	CHECK(data.pending.get() == (dir / "fresh").string() && data.pendingMove.get() && fs::exists(dir / "data" / "projects" / "AB12" / "history.bin"));
	CHECK(data.run("withdraw", {}, error).has_value() && data.pending.get().empty());
	CHECK(data.applyPending().empty() && data.inUse() == (dir / "data").string());
	/* asked again, and the start carries it out */
	data.run("request", {(dir / "fresh").string(), true}, error);
	CHECK(data.applyPending().empty() && data.inUse() == (dir / "fresh").string() && data.pending.get().empty());
	CHECK(fs::file_size(dir / "fresh" / "projects" / "AB12" / "history.bin") == 1000 && fs::exists(dir / "fresh" / "recovery" / "CD34" / "session.json"));
	CHECK(!fs::exists(dir / "data"));
	/* a folder holding other things: a Chimera folder inside it, without moving the data */
	CHECK(fromValue(data.run("request", {(dir / "docs").string(), false}, error).value_or(Value()), said) && said == "empty");
	CHECK(data.pending.get() == (dir / "docs" / "chimera").string() && !data.pendingMove.get());
	CHECK(data.applyPending().empty() && data.inUse() == (dir / "docs" / "chimera").string() && fs::exists(dir / "fresh" / "projects"));
	/* back, moving: a name already there stops it, and the old is whole */
	fs::create_directories(dir / "docs" / "chimera" / "projects");
	data.run("request", {(dir / "fresh").string(), true}, error);
	data.current.set((dir / "fresh").string());
	data.pending.set((dir / "docs" / "chimera").string());
	data.pendingMove.set(true);
	said = data.applyPending();
	CHECK(said.rfind("The data folder was not moved (", 0) == 0 && said.find("is already there") != std::string::npos);
	CHECK(data.inUse() == (dir / "fresh").string() && fs::file_size(dir / "fresh" / "projects" / "AB12" / "history.bin") == 1000 &&
		fs::exists(dir / "fresh" / "recovery" / "CD34"));
	/* the system's place */
	CHECK(fromValue(data.run("request", {std::string(), false}, error).value_or(Value()), said) && data.pending.get() == (dir / "standard").string());
	CHECK(data.applyPending().empty() && data.current.get().empty() && data.inUse() == (dir / "standard").string());
	/* CHIMERA_DATA_HOME decides, as Chimera's: in use, nothing asked for here, a change waiting not carried out */
	data.pending.set((dir / "fresh").string());
	data.environment.set((dir / "portable").string());
	CHECK(data.inUse() == (dir / "portable").string() && data.applyPending().empty() && data.pending.get() == (dir / "fresh").string());
	CHECK(!data.run("request", {(dir / "elsewhere").string(), true}, error) && error.find("CHIMERA_DATA_HOME") != std::string::npos);
	removeTree(dir);
}

/* Chimera's compile cache: a folder a game, by its SHA1, for a core that
 * compiles; the Pre-Compiled Modules window lists them, named by their
 * manifest when there is one, and removes them but the open machine's */
void precompiledModules()
{
	namespace fs = std::filesystem;
	CHECK(SessionViewModel::compileDirFor("/data/code", true, "ab12cd") == (fs::path("/data/code") / "AB12CD").string());
	CHECK(SessionViewModel::compileDirFor("/data/code", false, "ab12cd").empty());
	CHECK(SessionViewModel::compileDirFor("/data/code", true, "").empty() && SessionViewModel::compileDirFor("", true, "ab").empty());
	CHECK(SessionViewModel::compileDirFor("/data/code", true, "../x") == (fs::path("/data/code") / "___X").string());
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-code-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "AAAA" / "obj");
	fs::create_directories(dir / "BBBB");
	fs::create_directories(dir / "CCCC");
	std::ofstream(dir / "AAAA" / "obj" / "one.o") << std::string(100, 'o');
	std::ofstream(dir / "AAAA" / "manifest.json") << R"({"rom": "game.iso", "core": "RPCS3", "coreVersion": "0123456789abcdef", "compiled": "2026-10-20T10:00:00Z", "files": [{"name": "obj/one.o"}, {"name": "obj/two.o"}]})";
	std::ofstream(dir / "BBBB" / "partial.o") << "half";
	std::ofstream(dir / "CCCC" / "manifest.json") << R"({"rom": "other.iso", "core": "RPCS3", "compiled": "2026-10-22T10:00:00Z", "files": [{"name": "x.o"}]})";
	std::ofstream(dir / "CCCC" / "x.o") << "x";
	ManualDispatcher d;
	PrecompiledViewModel code(d);
	code.root.set(dir.string());
	code.inUse.set((dir / "CCCC").string());
	CHECK(code.games().size() == 3);
	/* newest first; a folder nothing names last, under its hash */
	CHECK(code.games()[0].name == "other.iso" && code.games()[0].complete && code.games()[0].open);
	CHECK(code.games()[1].name == "game.iso" && code.games()[1].modules == 2 && !code.games()[1].complete && code.games()[1].bytes > 100);
	CHECK(code.games()[2].name == "BBBB" && code.games()[2].unknown);
	/* Chimera's columns and words */
	{
		RowModel &rows = *code.rowLists()[0].model;
		auto text = [&](int64_t r, int32_t c) {
			std::string t;
			fromValue(rows.cell(r, c), t);
			return t;
		};
		CHECK(text(1, 10) == "RPCS3 0123456789ab" && text(2, 10) == "not recorded" && text(1, 11).size() == 16 && text(2, 11).empty());
		CHECK(text(1, 12) == "2" && text(2, 12).empty() && text(1, 14) == "error" && text(2, 14) == "grey" && text(0, 14) == "normal");
		CHECK(code.header.get().rfind("3 games, ", 0) == 0 &&
			  code.header.get().find(". Removing one means its game is compiled again the next time a project needs it, which costs minutes and never work.") != std::string::npos);
		CHECK(PrecompiledViewModel::sizeText(1536) == "2 KB" && PrecompiledViewModel::sizeText(3ull << 30) == "3.00 GB" &&
			  PrecompiledViewModel::sizeText(5ull << 20) == "5.0 MB");
		std::string error;
		CHECK(code.run("sizeOf", {std::string("1,2")}, error) == Value(PrecompiledViewModel::sizeText(code.games()[1].bytes + code.games()[2].bytes)));
	}
	std::string error;
	CHECK(!code.run("remove", {std::string("0,2")}, error) && error == "could not remove: other.iso (in use)");
	CHECK(!fs::exists(dir / "BBBB") && fs::exists(dir / "CCCC") && code.games().size() == 2);
	CHECK(code.total.get().find(" in 2 games") != std::string::npos);
	removeTree(dir);
}

void pianoRollWithoutAMachine()
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	/* the movie is the machine's: with none open there is none to fill or edit */
	auto n = roll.run("fill", {int64_t{1000000}}, error);
	CHECK(n && std::get<int64_t>(*n) == 0);
	CHECK(roll.frameCount.get() == 0);
	CHECK(roll.rowLists()[0].name == "frames" && roll.rowLists()[0].model->rowCount() == 0);
	CHECK(!roll.run("toggle", {int64_t{5}, int64_t{0}}, error) && error == "no such frame or button");
	/* the first row in view stays inside the movie */
	roll.visibleFrames.set(40);
	CHECK(roll.set("topFrame", int64_t{5000000}, error) && roll.topFrame.get() == 0);
}

/* SDL3's virtual joysticks, the little of them the tests use, declared as
 * SDL_joystick.h has them so the tests build without SDL's headers */
#ifndef _WIN32
namespace {
struct VirtualJoystickDesc
{
	uint32_t version; /* its own size */
	uint16_t type, padding, vendor_id, product_id;
	uint16_t naxes, nbuttons, nballs, nhats, ntouchpads, nsensors, padding2[2];
	uint32_t button_mask, axis_mask;
	const char *name;
	const void *touchpads, *sensors;
	void *userdata;
	void *callbacks[8];
};

struct VirtualPads
{
	uint32_t (*attach)(const VirtualJoystickDesc *) = nullptr;
	bool (*setButton)(void *, int, bool) = nullptr;
	bool (*setHat)(void *, int, uint8_t) = nullptr;
	bool (*setAxis)(void *, int, int16_t) = nullptr;
	void *(*open)(uint32_t) = nullptr;

	/* the SDL3 the program has loaded already, as the window's gamepads load it */
	bool find()
	{
		void *sdl = dlopen("libSDL3.so", RTLD_NOW | RTLD_NOLOAD);
		if (sdl == nullptr) sdl = dlopen("libSDL3.so.0", RTLD_NOW | RTLD_NOLOAD);
		if (sdl == nullptr) return false;
		attach = reinterpret_cast<decltype(attach)>(dlsym(sdl, "SDL_AttachVirtualJoystick"));
		setButton = reinterpret_cast<decltype(setButton)>(dlsym(sdl, "SDL_SetJoystickVirtualButton"));
		setHat = reinterpret_cast<decltype(setHat)>(dlsym(sdl, "SDL_SetJoystickVirtualHat"));
		setAxis = reinterpret_cast<decltype(setAxis)>(dlsym(sdl, "SDL_SetJoystickVirtualAxis"));
		open = reinterpret_cast<decltype(open)>(dlsym(sdl, "SDL_OpenJoystick"));
		return attach && setButton && setHat && setAxis && open;
	}

	/* a plain joystick (not a gamepad), by name; SDL's number for it, 0 when refused.
	 * With a USB vendor and product, a gamepad (SDL_JOYSTICK_TYPE_GAMEPAD), which
	 * SDL takes for that maker's pad */
	uint32_t add(const char *name, int axes, int buttons, int hats, uint16_t vendor = 0, uint16_t product = 0)
	{
		VirtualJoystickDesc desc{};
		desc.version = sizeof desc;
		if (vendor != 0)
		{
			desc.type = 1;
			desc.vendor_id = vendor;
			desc.product_id = product;
		}
		desc.naxes = static_cast<uint16_t>(axes);
		desc.nbuttons = static_cast<uint16_t>(buttons);
		desc.nhats = static_cast<uint16_t>(hats);
		desc.name = name;
		return attach(&desc);
	}
};

/* the prefix the pads give the one of this name ("J3 "), empty when none */
std::string padPrefix(const Gamepads &pads, const std::string &name)
{
	for (const std::string &n : pads.names())
	{
		const size_t open = n.find(" (");
		if (open != std::string::npos && n.substr(open + 2) == name + ")") return n.substr(0, open) + " ";
	}
	return "";
}
} // namespace
#endif

/* A binding shown by the pad in use: each face button as the pad prints it,
 * the saved names untouched */
bool padFacesShown()
{
	const std::string faces = "X1:Cross,Circle,Square,Triangle;X2:B,A,Y,X";
	CHECK(Gamepads::shown("X1 A", faces) == "X1 Cross");
	CHECK(Gamepads::shown("X1 A, X2 A", faces) == "X1 Cross, X2 B");
	CHECK(Gamepads::shown("Ctrl+X1 Y,X2 X", faces) == "Ctrl+X1 Triangle,X2 Y");
	/* not a face button, not a gamepad, a pad not open, no pads: as saved */
	CHECK(Gamepads::shown("X1 DpadUp, X1 LeftShoulder", faces) == "X1 DpadUp, X1 LeftShoulder");
	CHECK(Gamepads::shown("J1 B1, A, X", faces) == "J1 B1, A, X");
	CHECK(Gamepads::shown("X3 A", faces) == "X3 A");
	CHECK(Gamepads::shown("X1 A", "") == "X1 A");
	CHECK(Gamepads::shown("", faces).empty());
	return true;
}

/* SDL's virtual joystick stands in for a real pad: it is held, and the
 * names Chimera's bindings use come out */
bool gamepads()
{
#ifdef _WIN32
	return false;
#else
	Gamepads pads;
	if (!pads.available())
	{
		std::printf("SKIP the gamepad tests: %s\n", pads.problem().c_str());
		return false;
	}
	VirtualPads v;
	if (!v.find())
	{
		std::printf("SKIP the gamepad tests: this SDL3 has no virtual joysticks\n");
		return false;
	}
	std::vector<std::string> held;
	pads.poll(held);
	const size_t before = pads.names().size();
	/* a plain joystick: 2 axes, 4 buttons, 1 hat */
	const uint32_t id = v.add("Chimera Test Stick", 2, 4, 1);
	CHECK(id != 0);
	pads.poll(held);
	CHECK(pads.names().size() == before + 1);
	const std::string j = padPrefix(pads, "Chimera Test Stick");
	CHECK(j.size() > 1 && j[0] == 'J');
	void *joy = v.open(id); /* a second handle to the same device, to move it */
	CHECK(joy != nullptr);
	if (joy == nullptr) return true;
	v.setButton(joy, 2, true);
	v.setHat(joy, 0, 1 | 2); /* up and right */
	v.setAxis(joy, 1, -30000);
	pads.poll(held);
	auto has = [&](const std::string &n) { return std::find(held.begin(), held.end(), n) != held.end(); };
	CHECK(has(j + "B3"));
	CHECK(has(j + "POV0U") && has(j + "POV0R") && !has(j + "POV0D"));
	CHECK(has(j + "Y-") && !has(j + "Y+") && !has(j + "X+"));
	v.setButton(joy, 2, false);
	v.setHat(joy, 0, 0);
	v.setAxis(joy, 1, 0);
	pads.poll(held);
	CHECK(!has(j + "B3") && !has(j + "POV0U") && !has(j + "Y-"));

	/* a pad plugged in reads as pushed to the end before its first report (the
	 * 8BitDo Lite 2's sticks): not held, until the pad reports something */
	const uint32_t us = v.add("Chimera Test Unsettled", 2, 2, 0);
	CHECK(us != 0);
	void *usJoy = us != 0 ? v.open(us) : nullptr;
	CHECK(usJoy != nullptr);
	if (usJoy == nullptr) return true;
	v.setAxis(usJoy, 1, -32768);
	pads.poll(held);
	const std::string u = padPrefix(pads, "Chimera Test Unsettled");
	CHECK(u.size() > 1);
	CHECK(!has(u + "Y-"));
	pads.poll(held);
	CHECK(!has(u + "Y-"));
	/* a button pressed: the pad has reported, and its axes are read as they are */
	v.setButton(usJoy, 0, true);
	pads.poll(held);
	CHECK(has(u + "B1") && has(u + "Y-"));
	v.setButton(usJoy, 0, false);
	v.setAxis(usJoy, 1, 0);
	pads.poll(held);
	CHECK(!has(u + "B1") && !has(u + "Y-"));

	/* gamepads: the bottom face button is "A" on every pad, and shown as the
	 * pad prints it - a DualSense's Cross, a Switch Pro pad's B */
	const uint32_t ps = v.add("Chimera Test DualSense", 6, 15, 0, 0x054C, 0x0CE6);
	const uint32_t ns = v.add("Chimera Test Switch Pad", 6, 15, 0, 0x057E, 0x2009);
	CHECK(ps != 0 && ns != 0);
	pads.poll(held);
	const std::string x = padPrefix(pads, "Chimera Test DualSense"), n = padPrefix(pads, "Chimera Test Switch Pad");
	CHECK(x.size() > 1 && x[0] == 'X' && n.size() > 1 && n[0] == 'X');
	const std::string xp = x.substr(0, x.size() - 1), np = n.substr(0, n.size() - 1);
	const std::string faces = pads.faces();
	CHECK(faces.find(xp + ":Cross,Circle,Square,Triangle") != std::string::npos);
	CHECK(faces.find(np + ":B,A,Y,X") != std::string::npos);
	void *psJoy = v.open(ps), *nsJoy = v.open(ns);
	CHECK(psJoy != nullptr && nsJoy != nullptr);
	if (psJoy == nullptr || nsJoy == nullptr) return true;
	v.setButton(psJoy, 0, true); /* SDL_GAMEPAD_BUTTON_SOUTH */
	v.setButton(nsJoy, 0, true);
	pads.poll(held);
	CHECK(has(x + "A") && !has(x + "Cross") && has(n + "A") && !has(n + "B"));
	CHECK(Gamepads::shown(x + "A, Z", faces) == x + "Cross, Z");
	CHECK(Gamepads::shown(n + "A+" + n + "Y", faces) == n + "B+" + n + "X");
	/* each pad's model and the layout SDL's labels make */
	const std::string models = pads.models();
	CHECK(models.find("\"model\":\"054c:0ce6\",\"detected\":\"playstation\"") != std::string::npos ||
		models.find("\"model\": \"054c:0ce6\", \"detected\": \"playstation\"") != std::string::npos);
	CHECK(models.find("057e:2009") != std::string::npos && models.find("nintendo") != std::string::npos);
	/* a layout chosen for a model takes the place of SDL's labels, for that model only */
	pads.setLayouts({{"057e:2009", "playstation"}, {"054c:0ce6", "no such layout"}});
	const std::string chosen = pads.faces();
	CHECK(chosen.find(np + ":Cross,Circle,Square,Triangle") != std::string::npos);
	CHECK(chosen.find(xp + ":Cross,Circle,Square,Triangle") != std::string::npos);
	pads.setLayouts({{"057e:2009", "xbox"}});
	CHECK(pads.faces().find(np + ":A,B,X,Y") != std::string::npos);
	pads.setLayouts({});
	CHECK(pads.faces() == faces);
	v.setButton(psJoy, 0, false);
	v.setButton(nsJoy, 0, false);

	/* a pad that reports its face buttons by their letters, as the 8BitDo
	 * Lite 2 does in one mode: SDL takes it for a standard pad, its button 0
	 * (printed A, on the right) for the bottom one. Swapped, SDL's right button
	 * is the bottom one ("A"), and SDL's Xbox labels, swapped too, are Nintendo's */
	const uint32_t lt = v.add("Chimera Test Lettered Pad", 6, 15, 0, 0x1234, 0x5678);
	CHECK(lt != 0);
	pads.poll(held);
	const std::string l = padPrefix(pads, "Chimera Test Lettered Pad"), lp = l.substr(0, l.size() > 0 ? l.size() - 1 : 0);
	CHECK(l.size() > 1 && l[0] == 'X');
	CHECK(pads.faces().find(lp + ":A,B,X,Y") != std::string::npos);
	void *ltJoy = v.open(lt);
	CHECK(ltJoy != nullptr);
	if (ltJoy == nullptr) return true;
	pads.setSwapped({"1234:5678"});
	v.setButton(ltJoy, 1, true); /* SDL's right face button: the one printed B, at the bottom */
	pads.poll(held);
	CHECK(has(l + "A") && !has(l + "B"));
	v.setButton(ltJoy, 1, false);
	v.setButton(ltJoy, 3, true); /* SDL's top face button, taken as the left one ("X") */
	pads.poll(held);
	CHECK(has(l + "X") && !has(l + "Y"));
	v.setButton(ltJoy, 3, false);
	CHECK(pads.faces().find(lp + ":B,A,Y,X") != std::string::npos);
	CHECK(pads.models().find("nintendo") != std::string::npos);
	/* the other models as they were */
	CHECK(pads.faces().find(xp + ":Cross,Circle,Square,Triangle") != std::string::npos);
	pads.setSwapped({});
	v.setButton(ltJoy, 1, true);
	pads.poll(held);
	CHECK(has(l + "B"));
	v.setButton(ltJoy, 1, false);
	v.setButton(psJoy, 0, false);
	v.setButton(nsJoy, 0, false);
	return true;
#endif
}

/* A gamepad input caught for a binding: the next one pressed, a game open
 * or not, and not one held already */
bool padCatch()
{
#ifdef _WIN32
	return false;
#else
	VirtualPads v;
	if (!v.find())
	{
		std::printf("SKIP catching a gamepad input: no SDL3 with virtual joysticks\n");
		return false;
	}
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	std::string error;
	/* a window showing bindings open: the pads are looked at with no game and
	 * nothing caught, so what a pad plugged in prints is known at once */
	CHECK(session.padFaces.get().empty());
	CHECK(session.run("watchPads", {true}, error).has_value());
	CHECK(v.add("Chimera Watch DualSense", 6, 15, 0, 0x054C, 0x0CE6) != 0);
	CHECK(d.until([&] { return session.padFaces.get().find(":Cross,Circle,Square,Triangle") != std::string::npos; }, 10));
	CHECK(session.padModels.get().find("054c:0ce6") != std::string::npos);
	/* a layout chosen for the DualSense's model: its labels follow, and it is kept in padLayouts */
	CHECK(session.run("setPadLayout", {std::string("054c:0ce6"), std::string("nintendo")}, error).has_value());
	CHECK(session.padLayouts.get().find("\"054c:0ce6\"") != std::string::npos && session.padLayouts.get().find("nintendo") != std::string::npos);
	CHECK(d.until([&] { return session.padFaces.get().find(":B,A,Y,X") != std::string::npos &&
		session.padFaces.get().find("Cross") == std::string::npos; }, 10));
	CHECK(!session.run("setPadLayout", {std::string("054c:0ce6"), std::string("sega")}, error).has_value() && !error.empty());
	error.clear();
	/* back to what SDL says, and nothing kept */
	CHECK(session.run("setPadLayout", {std::string("054c:0ce6"), std::string("auto")}, error).has_value());
	CHECK(session.padLayouts.get().find("054c:0ce6") == std::string::npos);
	CHECK(d.until([&] { return session.padFaces.get().find(":Cross,Circle,Square,Triangle") != std::string::npos; }, 10));
	/* the DualSense's model swapped: kept in padSwapped, and its labels follow */
	CHECK(session.run("setPadSwap", {std::string("054c:0ce6"), true}, error).has_value());
	CHECK(session.padSwapped.get().find("054c:0ce6") != std::string::npos);
	CHECK(d.until([&] { return session.padFaces.get().find(":Circle,Cross,Triangle,Square") != std::string::npos; }, 10));
	CHECK(session.run("setPadSwap", {std::string("054c:0ce6"), false}, error).has_value());
	CHECK(session.padSwapped.get().find("054c:0ce6") == std::string::npos);
	CHECK(d.until([&] { return session.padFaces.get().find(":Cross,Circle,Square,Triangle") != std::string::npos; }, 10));
	CHECK(session.run("watchPads", {false}, error).has_value());
	const uint32_t id = v.add("Chimera Catch Stick", 0, 4, 0);
	void *joy = id != 0 ? v.open(id) : nullptr;
	CHECK(joy != nullptr);
	if (joy == nullptr) return true;
	/* a button held when the catch starts is not the one pressed */
	v.setButton(joy, 0, true);
	CHECK(session.run("catchPad", {}, error).has_value() && session.catchingPad.get() && session.caughtPad.get().empty());
	CHECK(!d.until([&] { return !session.caughtPad.get().empty(); }, 1));
	v.setButton(joy, 3, true);
	CHECK(d.until([&] { return !session.caughtPad.get().empty(); }, 10));
	const std::string caught = session.caughtPad.get();
	CHECK(caught.size() > 4 && caught[0] == 'J' && caught.substr(caught.size() - 3) == " B4" && !session.catchingPad.get());
	v.setButton(joy, 3, false);
	/* stopped, nothing is caught */
	CHECK(session.run("catchPad", {}, error).has_value() && session.run("stopCatchPad", {}, error).has_value());
	v.setButton(joy, 2, true);
	CHECK(!d.until([&] { return !session.caughtPad.get().empty(); }, 1) && !session.catchingPad.get());
	v.setButton(joy, 0, false);
	v.setButton(joy, 2, false);
	return true;
#endif
}

/* How fast the machine runs, and its sound, as Chimera has them: its
 * speeds a step at a time, the volume in tens; then the machine itself at a
 * quarter of its speed, at four times it, and as fast as it can */
bool speedAndSound(const char *package, const char *rom)
{
	std::vector<int16_t> out;
	const int16_t samples[] = {1000, -1000, 32767, -32768};
	Sound::scale(samples, 2, 50, out);
	CHECK(out == std::vector<int16_t>({500, -500, 16383, -16384}));
	Sound::scale(samples, 2, 0, out);
	CHECK(out == std::vector<int16_t>({0, 0, 0, 0}));
	Sound::scale(samples, 2, 150, out);
	CHECK(out == std::vector<int16_t>({1000, -1000, 32767, -32768}));

	/* Chimera's Sound window: the volume a frame is heard at */
	CHECK(SessionViewModel::frameVolume(true, 80, false, true, 50, false, true) == 80);
	CHECK(SessionViewModel::frameVolume(true, 80, true, true, 50, false, true) == 40);
	CHECK(SessionViewModel::frameVolume(true, 80, true, false, 50, false, true) == 0);
	CHECK(SessionViewModel::frameVolume(true, 80, false, true, 50, true, true) == 0);
	CHECK(SessionViewModel::frameVolume(true, 80, false, true, 50, true, false) == 80);
	CHECK(SessionViewModel::frameVolume(false, 80, false, true, 50, false, true) == 0);
	/* the buffer: a frame's sound (735 pairs at 60 a second) dropped once a
	 * buffer's worth waits; OpenAL's device that plays to nowhere */
	{
		std::vector<int16_t> frame(735 * 2, 100);
		Sound small("", 50);
		if (small.available())
		{
			for (int i = 0; i < 20; i++) small.play(frame.data(), 735);
			std::printf("sound buffer 50 ms: %lld queued, %lld dropped\n", static_cast<long long>(small.queued()),
				static_cast<long long>(small.dropped()));
			CHECK(small.queued() <= 2205 && small.queued() >= 1470 && small.queued() + small.dropped() == 20 * 735);
			Sound large("", 1000);
			for (int i = 0; i < 20; i++) large.play(frame.data(), 735);
			CHECK(large.queued() == 20 * 735 && large.dropped() == 0);
			CHECK(!small.devices().empty());
			Sound none("no such sound device");
			CHECK(!none.available() && none.problem() == "the sound device no such sound device would not open");
		}
		else
			std::printf("SKIP the sound buffer: %s\n", small.problem().c_str());
	}

	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	std::string error;
	auto step = [&](const char *command) {
		session.run(command, {}, error);
		return session.speedPercent.get();
	};
	CHECK(step("speedUp") == 150 && step("speedUp") == 200 && step("speedDown") == 150 && step("speedReset") == 100);
	CHECK(session.status.get() == "Speed: 100%");
	session.speedPercent.set(1);
	CHECK(step("speedDown") == 1 && step("speedUp") == 3);
	session.speedPercent.set(6400);
	CHECK(step("speedUp") == 6400 && step("speedDown") == 3200);
	session.volume.set(95);
	session.run("volumeUp", {}, error);
	CHECK(session.volume.get() == 100 && session.status.get() == "Volume 100");
	for (int i = 0; i < 12; i++) session.run("volumeDown", {}, error);
	CHECK(session.volume.get() == 0);
	session.run("toggleSound", {}, error);
	CHECK(!session.soundOn.get() && session.status.get() == "Sound off");
	session.run("toggleThrottle", {}, error);
	CHECK(session.unthrottled.get() && session.status.get() == "Unthrottled");
	session.run("toggleThrottle", {}, error);

	/* while the core starts the machine the window says so, and stops saying
	 * it once the machine is up (issue 566: a game that loads for a minute) */
	std::vector<std::string> startingSaid;
	Connection startingWatch = session.starting.changed.connect([&] { startingSaid.push_back(session.starting.get()); });
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	CHECK(d.until([&] { return session.starting.get().empty(); }, 5));
	CHECK(startingSaid.size() == 2 && startingSaid[0] == "Opening " + std::filesystem::path(rom).stem().string() + "..." && startingSaid[1].empty());
	startingWatch.disconnect();
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	/* frames run in a stretch of time, at a speed (the machine runs at 60 a second) */
	auto framesIn = [&](double seconds) {
		const int64_t from = session.frame.get();
		session.run("play", {}, error);
		d.until([] { return false; }, seconds);
		session.run("pause", {}, error);
		d.until([&] { return !session.running.get(); }, 5);
		return session.frame.get() - from;
	};
	session.speedPercent.set(25);
	const int64_t quarter = framesIn(1.0);
	session.speedPercent.set(400);
	const int64_t four = framesIn(1.0);
	session.speedPercent.set(100);
	session.unthrottled.set(true);
	const int64_t free = framesIn(0.5);
	session.unthrottled.set(false);
	std::printf("speed: %lld frames a second at 25%%, %lld at 400%%, %lld in half a second unthrottled\n",
		static_cast<long long>(quarter), static_cast<long long>(four), static_cast<long long>(free));
	CHECK(quarter >= 8 && quarter <= 25);
	CHECK(four >= 120 && four <= 260);
	CHECK(free > 260);
	/* a machine that changes its rate as it runs is played at its new rate
	 * (issue 569): the synth runs at as many frames a second as RAM's last
	 * byte says, when it is not 0 */
	CHECK(session.run("writeMemory", {std::string("RAM"), int64_t{4095}, std::string("\x1e")}, error).has_value());
	const int64_t thirty = framesIn(1.0);
	CHECK(session.run("writeMemory", {std::string("RAM"), int64_t{4095}, std::string(1, '\0')}, error).has_value());
	std::printf("speed: %lld frames a second with the machine at 30\n", static_cast<long long>(thirty));
	CHECK(thirty >= 22 && thirty <= 38);
	/* a machine that cannot keep up loses no speed to the clock throttle
	 * (issue 768). Each frame here is made to take a time of its own, by a
	 * wait after it: frames that take turns being slow (100 ms, more than
	 * four frames at 60 a second) and quick are slower than 60 a second on
	 * average, and at 100% they must run as fast as unthrottled. Before, the
	 * throttle moved its timetable to "now" after each slow frame and the
	 * quick frame then waited out a whole frame: 16.8 frames a second at
	 * 100% where unthrottled ran 19.5. A machine that keeps up on average
	 * (25 ms and quick) is still held to 60 a second, and a single stall of
	 * 600 ms is made up by four frames at most, not raced back. */
	{
		std::atomic<int> pattern{0};
		std::atomic<int64_t> count{0};
		const int hook = session.addMachineHooks([&](ce_session *) {
			const int64_t n = count.fetch_add(1);
			const int p = pattern.load();
			const int ms = p == 1 ? (n % 2 == 0 ? 100 : 0) : p == 2 ? (n % 2 == 0 ? 25 : 0) : p == 3 ? (n == 10 ? 600 : 0) : 0;
			if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
		}, {});
		/* frames a second over the time the clock says the machine ran */
		auto rate = [&](int which, double seconds) {
			pattern = which;
			count = 0;
			const int64_t from = session.frame.get();
			const auto began = std::chrono::steady_clock::now();
			session.run("play", {}, error);
			d.until([] { return false; }, seconds);
			session.run("pause", {}, error);
			d.until([&] { return !session.running.get(); }, 5);
			const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
			return took > 0 ? static_cast<double>(session.frame.get() - from) / took : 0.0;
		};
		const double slow = rate(1, 2.5);
		session.unthrottled.set(true);
		const double slowFree = rate(1, 2.5);
		session.unthrottled.set(false);
		const double keeps = rate(2, 2.0);
		const double stalled = rate(3, 2.0);
		pattern = 0;
		session.removeMachineHooks(hook);
		std::printf("slow and quick frames: %.1f a second at 100%%, %.1f unthrottled; "
			"%.1f a second keeping up; %.1f with a stall of 600 ms\n", slow, slowFree, keeps, stalled);
		CHECK(slowFree > 15 && slow >= slowFree * 0.93);
		CHECK(keeps >= 54 && keeps <= 66);
		/* 2 s less the stall at 60 a second, and four frames made up, is
		 * 44 a second; made up in full, it would be 60 */
		CHECK(stalled <= 51);
	}
	/* the average speed: frames run freely over their time, counted from
	 * when it is turned on; time paused and frames advanced by hand are not */
	{
		auto average = [&] {
			double v = -1;
			std::sscanf(session.averageFpsText.get().c_str(), "avg %lf fps", &v);
			return v;
		};
		session.showAverageFps.set(true);
		CHECK(session.averageFpsText.get().empty());
		for (int i = 0; i < 10; i++) session.run("frameAdvance", {}, error);
		d.until([] { return false; }, 0.3);
		CHECK(session.averageFpsText.get().empty());
		framesIn(1.0);
		const double first = average();
		d.until([] { return false; }, 1.0);
		framesIn(0.5);
		const double second = average();
		std::printf("average: %.1f fps, %.1f after a second paused\n", first, second);
		CHECK(first > 50 && first < 70 && second > 50 && second < 70);
		session.run("resetAverageFps", {}, error);
		CHECK(session.averageFpsText.get().empty());
		session.speedPercent.set(400);
		framesIn(0.5);
		session.speedPercent.set(100);
		CHECK(average() > 150);
		session.showAverageFps.set(false);
	}
	/* Turbo held: as fast as it goes, one frame in three drawn (fastDrawOneIn),
	 * the speed marked >>>>; let go, every frame is drawn again */
	auto serial = [&] {
		Picture::Frame f;
		session.screen.takeIfNewer(UINT64_MAX, f);
		return f.serial;
	};
	{
		session.showFps.set(true);
		session.run("play", {}, error);
		CHECK(d.until([&] { return session.running.get(); }, 5));
		session.holdTurbo(true);
		d.until([] { return false; }, 0.2);
		const uint64_t drawn = serial();
		const int64_t from = session.frame.get();
		d.until([] { return false; }, 0.5);
		const int64_t ran = session.frame.get() - from;
		const int64_t shown = static_cast<int64_t>(serial() - drawn);
		std::printf("turbo: %lld frames in half a second, %lld drawn\n", static_cast<long long>(ran), static_cast<long long>(shown));
		/* the frame count and the picture's serial are read one after the
		 * other, and a fast machine runs a few frames in between: 4243 frames
		 * and 1412 drawn on a Windows arm64 runner. So a margin that grows
		 * with the frames, 1 in 100; every frame drawn, or one in two, is
		 * still far outside it. */
		CHECK(ran > 60 && std::llabs(shown * 3 - ran) <= 6 + ran / 100);
		CHECK(session.fpsText.get().find(" >>>>") != std::string::npos);
		session.holdTurbo(false);
		CHECK(d.until([&] { return serial() != drawn; }, 5));
		CHECK(d.until([&] { return session.fpsText.get().find(">>") == std::string::npos; }, 5));
		session.run("pause", {}, error);
		CHECK(d.until([&] { return !session.running.get(); }, 5));
	}
	auto advanced = [&](int64_t by) {
		const int64_t from = session.frame.get();
		session.run("frameAdvance", {}, error);
		return d.until([&] { return session.frame.get() == from + by; }, 20) && (d.until([] { return false; }, 0.05), session.frame.get() == from + by);
	};
	/* Speed/Skip: frames drawn and frames run, while running */
	{
		auto ran = [&](double seconds) {
			const int64_t f0 = session.frame.get();
			const uint64_t s0 = serial();
			session.run("play", {}, error);
			d.until([] { return false; }, seconds);
			session.run("pause", {}, error);
			d.until([&] { return !session.running.get(); }, 5);
			d.until([] { return false; }, 0.1);
			return std::make_pair(session.frame.get() - f0, static_cast<int64_t>(serial() - s0));
		};
		/* no frame skip (owner, 2026-10-24, as Chimera's is gone): every frame
		 * run is drawn, at the machine's speed and unthrottled alike */
		CHECK(!session.run("setFrameSkip", {int64_t{2}}, error).has_value() && !session.get("frameSkip").has_value());
		auto [frames, drawn] = ran(0.5);
		std::printf("running: %lld frames, %lld drawn\n", static_cast<long long>(frames), static_cast<long long>(drawn));
		CHECK(frames > 20 && drawn == frames);
		/* unthrottled: one in three, as Turbo; every frame when asked */
		session.unthrottled.set(true);
		std::tie(frames, drawn) = ran(0.3);
		std::printf("unthrottled: %lld frames, %lld drawn\n", static_cast<long long>(frames), static_cast<long long>(drawn));
		CHECK(frames > 200 && std::llabs(drawn * 3 - frames) <= 6);
		session.fastDrawOneIn.set(1);
		std::tie(frames, drawn) = ran(0.3);
		CHECK(frames > 200 && drawn == frames);
		session.fastDrawOneIn.set(30);
		CHECK(session.fastDrawOneIn.get() == 10);
		session.fastDrawOneIn.set(3);
		session.unthrottled.set(false);
		/* fast forward at its own speed, 400% (240 frames a second), not as
		 * fast as it goes, every frame drawn. The rate is taken over the time
		 * the clock says passed, not the second asked for: on a busy test
		 * runner the wait can run long or the machine can stall for a moment,
		 * and the count over a "second" then fell outside 180-280 (macOS CI,
		 * 41e2641f). Up to three tries; one inside the range is enough, since a
		 * fast forward that is not held to its speed, or never reaches it, fails
		 * all three. */
		bool fastInRange = false;
		for (int attempt = 0; attempt < 3 && !fastInRange; attempt++)
		{
			session.run("play", {}, error);
			const uint64_t drawnBefore = serial();
			session.holdFastForward(true);
			const int64_t from = session.frame.get();
			const auto began = std::chrono::steady_clock::now();
			d.until([] { return false; }, 1.0);
			const int64_t fast = session.frame.get() - from;
			const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
			session.holdFastForward(false);
			session.run("pause", {}, error);
			CHECK(d.until([&] { return !session.running.get(); }, 5));
			/* counted once the last frame's picture has arrived: read at once, a
			 * slow machine's count was one short (CI, e47945e) */
			d.until([] { return false; }, 0.1);
			const int64_t fastDrawn = static_cast<int64_t>(serial() - drawnBefore);
			CHECK(fastDrawn >= fast);
			const double rate = took > 0 ? static_cast<double>(fast) / took : 0;
			std::printf("fast forward: %lld frames in %.3f s, %.0f a second\n", static_cast<long long>(fast), took, rate);
			fastInRange = rate >= 180 && rate <= 280;
		}
		CHECK(fastInRange);
	}
	/* Display Nothing: the frame runs and is not drawn */
	{
		session.displayNothing.set(true);
		const uint64_t was = serial();
		CHECK(advanced(1) && serial() == was);
		session.displayNothing.set(false);
		CHECK(advanced(1) && d.until([&] { return serial() != was; }, 5));
	}
	/* Skip Lag Frames: a frame advance stops on a frame that read the pad;
	 * once the game is lost (walked into a hazard) no frame reads it, and the
	 * advance runs on past them, 600 at most */
	{
		session.skipLagFrames.set(true);
		CHECK(advanced(1));
		session.key("Down", true);
		for (int i = 0; i < 4; i++) CHECK(advanced(1));
		session.key("Down", false);
		session.key("Right", true);
		for (int i = 0; i < 2; i++) CHECK(advanced(1));
		session.key("Right", false);
		CHECK(session.readDomain("RAM").at(0) == 2);
		CHECK(advanced(601));
		session.skipLagFrames.set(false);
		CHECK(advanced(1));
	}
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

/* Chimera's counters over the picture: the frame counter, the lag counter,
 * the input of the frame just run and the speed, worked out as Chimera
 * writes them */
bool overlay(const char *package, const char *rom)
{
	{
		/* players in turn, the console's last; buttons, then analog controls */
		const std::vector<std::string> buttons = {"Power", "P1 Up", "P2 A", "P1 B", "P10 C"};
		std::vector<SessionViewModel::Axis> axes(3);
		axes[0].name = "P2 Dial";
		axes[1].name = "Slider";
		axes[2].name = "P1 Paddle";
		axes[2].neutral = 128;
		const uint64_t mask = 1 | 4 | 8;
		CHECK(SessionViewModel::inputDisplay(buttons, "PUABC", axes, Buttons::first64(mask), {5, 0, 128}) == " B      A    5, P      ");
		CHECK(SessionViewModel::inputDisplay(buttons, "PUABC", axes, Buttons::first64(0), {-1234, 7, 0}) == "      0, -1234,      7,");
	}
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	session.showFrameCounter.set(true);
	session.showInput.set(true);
	session.showLagCounter.set(true);
	session.showFps.set(true);
	CHECK(session.frameCounterText.get() == "0/0" && session.inputText.get().empty() && session.lagCount.get() == 0);
	/* three frames with Down held, then one with nothing */
	session.key("Down", true);
	for (int i = 0; i < 3; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 3; }, 20));
	session.key("Down", false);
	std::printf("overlay: [%s] [%s] lags %lld mnemonics [%s]\n", session.frameCounterText.get().c_str(), session.inputText.get().c_str(),
		static_cast<long long>(session.lagCount.get()), session.mnemonics().c_str());
	/* recording: every frame is the movie's new end, so not (Finished) (issue 433) */
	CHECK(session.frameCounterText.get() == "3/2");
	CHECK(session.inputText.get() == std::string(" ") + session.mnemonics()[1] + "      ");
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 4; }, 20));
	CHECK(session.inputText.get() == "        " && session.frameCounterText.get() == "4/2");
	/* the lag frames are the machine's, counted up to the frame */
	int64_t lags = 0;
	for (int64_t f = 0; f < 4; f++) lags += inputs.lagAt(f) ? 1 : 0;
	CHECK(session.lagCount.get() == lags && session.lagFrame.get() == inputs.lagAt(3));
	/* lag frames the counter did not hear of while it was off are counted
	 * when it is on again (this game reads its input every frame: the
	 * flags are set here), and a frame run adds its own */
	session.showLagCounter.set(false);
	inputs.setLag(1, true);
	inputs.setLag(3, true);
	session.showLagCounter.set(true);
	CHECK(lags == 0 && session.lagCount.get() == 2);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 5; }, 20));
	CHECK(session.lagCount.get() == 2 + (inputs.lagAt(0) ? 1 : 0) + (inputs.lagAt(2) ? 1 : 0) + (inputs.lagAt(4) ? 1 : 0));
	CHECK(session.frameCounterText.get() == "5/2");
	/* not recording, past the last input is (Finished), said at once */
	session.recordingMode.set(false);
	CHECK(session.frameCounterText.get() == "5/2 (Finished)");
	session.recordingMode.set(true);
	CHECK(session.frameCounterText.get() == "5/2");
	CHECK(session.fpsText.get().size() > 4 && session.fpsText.get().substr(session.fpsText.get().size() - 4) == " fps");
	/* the speed shown stays as it was when paused, and a frame advanced by hand afterwards does not count the
	 * pause (issue 448: it went to 0) */
	session.run("play", {}, error);
	CHECK(d.until([&] { return session.running.get() && session.fps.get() > 0; }, 20));
	session.run("pause", {}, error);
	CHECK(d.until([&] { return !session.running.get(); }, 20));
	const double kept = session.fps.get();
	d.until([] { return false; }, 0.7);
	const int64_t paused = session.frame.get();
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == paused + 1; }, 20));
	CHECK(kept > 0 && session.fps.get() == kept);
	/* a frame with input past the last makes it the last; back before it, not finished */
	session.run("seek", {int64_t{1}}, error);
	CHECK(d.until([&] { return session.frame.get() == 1; }, 20));
	CHECK(session.frameCounterText.get() == "1/2" && session.inputText.get() == std::string(" ") + session.mnemonics()[1] + "      ");
	CHECK(session.lagCount.get() == (inputs.lagAt(0) ? 1 : 0));
	/* edits as TAStudio makes them, the movie's length kept: an input past
	 * the last makes it the last, and the last ones cleared leave none
	 * (issue 568: it said 1/2 until the counter was turned off and on) */
	const Buttons down = inputs.at(0);
	CHECK(down.any() && inputs.size() >= 5);
	inputs.set(4, down);
	session.edited(4);
	CHECK(d.until([&] { return session.frameCounterText.get() == "1/4"; }, 20));
	for (int64_t f = 0; f < inputs.size(); f++) inputs.set(f, Buttons());
	session.edited(0);
	/* the machine goes back to the edit, frame 0 */
	CHECK(d.until([&] { return session.frameCounterText.get() == "0/0"; }, 20));
	std::printf("overlay after edits: [%s]\n", session.frameCounterText.get().c_str());
	/* a script's lag changes on a long movie with no input: the counter
	 * does not look through the movie for its last input each time */
	{
		session.run("seek", {int64_t{3}}, error);
		CHECK(d.until([&] { return session.frameCounterText.get() == "3/0"; }, 20));
		const int64_t was = inputs.size();
		inputs.resize(200000);
		session.edited(was);
		CHECK(d.until([&] { return inputs.size() == 200000 && session.frameCounterText.get() == "3/0"; }, 20));
		const auto start = std::chrono::steady_clock::now();
		for (int i = 0; i < 100; i++) session.run("setIsLagged", {i % 2 == 0}, error);
		std::printf("overlay: 100 lag changes on a 200,000-frame movie took %.3f s\n",
			std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
		inputs.resize(was);
		session.edited(was);
		CHECK(d.until([&] { return session.frameCounterText.get() == "3/0"; }, 20));
		session.run("seek", {int64_t{1}}, error);
		CHECK(d.until([&] { return session.frame.get() == 1; }, 20));
	}
	/* the picture goes with the machine (issue 432), and a machine opened shows nothing of the last one's
	 * until it draws (issue 464) */
	Picture::Frame shown;
	CHECK(session.screen.takeIfNewer(UINT64_MAX, shown) && shown.width > 0);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	CHECK(session.screen.takeIfNewer(UINT64_MAX, shown) && shown.width == 0 && shown.pixels.empty());
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	CHECK(session.frame.get() == 0 && session.screen.takeIfNewer(UINT64_MAX, shown) && shown.width == 0);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

std::string readFile(const std::filesystem::path &p);

/* The piano roll's columns shown and hidden, as Chimera's TAStudio keeps
 * them: its default-hidden controls, and the project's own list in
 * Chimera's shape, written where the project had none and only marked
 * shown or hidden where it had its own */
bool pianoRollColumns(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	using json::Json;
	CHECK(SessionViewModel::hiddenByDefault("Power") && SessionViewModel::hiddenByDefault("Reset") &&
		SessionViewModel::hiddenByDefault("Key A") && SessionViewModel::hiddenByDefault("Eject Disk") &&
		SessionViewModel::hiddenByDefault("Play Tape") && SessionViewModel::hiddenByDefault("Tilt X") &&
		!SessionViewModel::hiddenByDefault("P1 Up") && !SessionViewModel::hiddenByDefault("P1 Keyboard"));
	/* issue 654: a keypad whose every button is named "Key ..." is not hidden whole */
	{
		using Names = std::vector<std::string>;
		const Names keypad{"Key 0", "Key 1", "Key 2", "Key F"};
		CHECK(SessionViewModel::defaultHiddenColumns(keypad, false, {}).empty());
		CHECK(SessionViewModel::defaultHiddenColumns({"Key A", "Reset", "Power"}, false, {}).empty());
		/* with one control that is not hidden by name, the rest are hidden as before */
		CHECK((SessionViewModel::defaultHiddenColumns({"Key A", "Reset", "P1 Up"}, false, {}) == Names{"Key A", "Reset"}));
		/* a package's own list is kept as it is, even an empty one */
		CHECK((SessionViewModel::defaultHiddenColumns(keypad, true, {"Key 1"}) == Names{"Key 0", "Key 2", "Key F"}));
		CHECK((SessionViewModel::defaultHiddenColumns(keypad, true, {}) == keypad));
		CHECK(SessionViewModel::defaultHiddenColumns({}, false, {}).empty());
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-columns-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	const fs::path fresh = dir / "fresh.chimeraProject", own = dir / "own.chimeraProject";
	auto tastudioOf = [](const fs::path &path) {
		const char *err = nullptr;
		ce_project *p = ce_project_open(path.string().c_str(), &err);
		std::string t;
		if (p != nullptr)
		{
			uint64_t len = 0;
			const char *text = ce_project_tastudio_text(p, &len);
			if (text != nullptr) t.assign(text, static_cast<size_t>(len));
			ce_project_free(p);
		}
		return t;
	};
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		session.turboSeek.set(true);
		PianoRollViewModel roll(d, inputs, session);
		std::string error;
		openGame(session, package, (dir / "walker.testrom").string(), error);
		CHECK(d.until([&] { return session.isOpen.get() && roll.frames().columnCount() == 8; }, 60));
		CHECK(roll.hiddenColumns.get().empty());
		CHECK(roll.run("hideColumn", {std::string("P1 B")}, error).has_value() && roll.hiddenColumns.get() == "P1 B");
		CHECK(roll.frames().columnHidden(5) && !roll.frames().columnHidden(4));
		RowModel *columns = nullptr;
		for (const auto &r : roll.rowLists())
			if (r.name == "columns") columns = r.model;
		bool shown = true;
		CHECK(columns != nullptr && columns->rowCount() == 8);
		if (columns != nullptr) fromValue(columns->cell(5, 2), shown);
		CHECK(!shown);
		CHECK(session.run("saveProject", {fresh.string()}, error).has_value());
		CHECK(d.until([&] { return session.projectPath.get() == fresh.string(); }, 20));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	/* written in Chimera's shape: one roll, the cursor and frame columns, then the controls */
	{
		Json t;
		std::string jerr;
		CHECK(json::parse(tastudioOf(fresh), t, jerr));
		const Json *o = t.find("o");
		const Json *rolls = o != nullptr ? o->find("Columns") : nullptr;
		CHECK(rolls != nullptr && rolls->items.size() == 1 && rolls->items[0].items.size() == 10);
		if (rolls != nullptr && rolls->items.size() == 1 && rolls->items[0].items.size() == 10)
		{
			const Json &cs = rolls->items[0];
			CHECK(cs.items[0].find("Name")->text == "CursorColumn" && cs.items[1].find("Text")->text == "Frame#");
			CHECK(cs.items[2].find("Name")->text == "P1 Up" && cs.items[2].find("Text")->text == "U" && cs.items[2].find("Visible")->boolean);
			CHECK(cs.items[7].find("Name")->text == "P1 B" && !cs.items[7].find("Visible")->boolean);
			/* a script sees the package's header as the column's text (issue 607), else the mnemonic */
			CHECK(cs.items[8].find("Name")->text == "P1 Select" && cs.items[8].find("Text")->text == "SEL");
			CHECK(cs.items[9].find("Name")->text == "P1 Start" && cs.items[9].find("Text")->text == "S");
		}
	}
	/* a project with Chimera's own columns (widths and all): its hidden ones
	 * read, and only shown or hidden changed when saved */
	{
		const char *err = nullptr;
		ce_project *p = ce_project_open(fresh.string().c_str(), &err);
		CHECK(p != nullptr);
		if (p == nullptr) return true;
		const std::string chimeraOwn = "{\"o\": {\"$type\": \"an old type name\", \"HorizontalOrientation\": false, \"Columns\": [[{\"VerticalWidth\": 12, \"HorizontalHeight\": 12, \"Left\": 0, \"Right\": 14, "
			"\"Name\": \"CursorColumn\", \"Text\": \"\", \"Visible\": true, \"Emphasis\": false, \"Rotatable\": false}, "
			"{\"VerticalWidth\": 15, \"HorizontalHeight\": 10, \"Left\": 69, \"Right\": 87, \"Name\": \"P1 Up\", \"Text\": \"U\", "
			"\"Visible\": false, \"Emphasis\": true, \"Rotatable\": false}, "
			"{\"VerticalWidth\": 15, \"HorizontalHeight\": 10, \"Left\": 87, \"Right\": 105, \"Name\": \"P1 Down\", \"Text\": \"D\", "
			"\"Visible\": true, \"Emphasis\": false, \"Rotatable\": false}]], \"GreenzonePeriod\": 1}}";
		CHECK(ce_project_set_tastudio_text(p, chimeraOwn.c_str(), &err) == 0);
		CHECK(ce_project_save(p, own.string().c_str(), &err) == 0);
		ce_project_free(p);
	}
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		session.turboSeek.set(true);
		PianoRollViewModel roll(d, inputs, session);
		std::string error;
		session.run("openProject", {own.string(), std::string(package)}, error);
		/* the project said open too: saving waits on it */
		CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get() && roll.hiddenColumns.get() == "P1 Up"; }, 60));
		CHECK(roll.run("showColumn", {std::string("P1 Up")}, error).has_value());
		CHECK(roll.run("hideColumn", {std::string("P1 Down")}, error).has_value());
		/* TAStudio's Rotate, kept in the project as Chimera keeps it */
		CHECK(!roll.horizontal.get());
		roll.horizontal.set(true);
		CHECK(session.run("saveProject", {}, error).has_value());
		CHECK(d.until([&] { return session.status.get().rfind("Saved", 0) == 0; }, 20));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	{
		Json t;
		std::string jerr;
		CHECK(json::parse(tastudioOf(own), t, jerr));
		const Json *o = t.find("o");
		const Json *rolls = o != nullptr ? o->find("Columns") : nullptr;
		CHECK(rolls != nullptr && rolls->items.size() == 1 && rolls->items[0].items.size() == 3);
		if (rolls != nullptr && rolls->items.size() == 1 && rolls->items[0].items.size() == 3)
		{
			const Json &up = rolls->items[0].items[1], &down = rolls->items[0].items[2];
			CHECK(up.find("Visible")->boolean && up.find("Emphasis")->boolean && up.find("VerticalWidth")->number() == 15);
			CHECK(!down.find("Visible")->boolean && down.find("Right")->number() == 105);
		}
		const Json *across = o != nullptr ? o->find("HorizontalOrientation") : nullptr;
		CHECK(across != nullptr && across->kind == Json::Kind::Bool && across->boolean);
		/* the old type name it carried is not written back */
		CHECK(o != nullptr && o->find("$type") == nullptr);
	}
	{
		/* opened again: turned, as it was saved */
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		session.turboSeek.set(true);
		PianoRollViewModel roll(d, inputs, session);
		std::string error;
		session.run("openProject", {own.string(), std::string(package)}, error);
		CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get() && roll.horizontal.get(); }, 60));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	removeTree(dir);
	return true;
}

/* Chimera's autohold and autofire: armed by their hotkey, a button pressed
 * changes over; held or fired, it goes into the frames run */
bool autoholdAndAutofire(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get() && session.buttonNames().size() == 8; }, 60));
	/* the key the package gives P1 A, and Down's */
	std::string keyA = session.defaultBindingTexts()[4];
	keyA = keyA.substr(0, keyA.find(','));
	auto press = [&](const std::string &k) {
		session.key(k, true);
		session.key(k, false);
	};
	auto advance = [&](int n) {
		const int64_t to = session.frame.get() + n;
		for (int i = 0; i < n; i++) session.run("frameAdvance", {}, error);
		return d.until([&] { return session.frame.get() == to; }, 20);
	};
	/* not armed, a press is only a press */
	press(keyA);
	CHECK(session.autoheld.get().empty());
	session.armAutohold(true);
	CHECK(session.stickyArmed.get());
	press(keyA);
	session.armAutohold(false);
	CHECK(session.autoheld.get() == "P1 A" && !session.stickyArmed.get() && session.stickyText.get() == "Held: P1 A ");
	CHECK(advance(2));
	CHECK((inputs.at(0).low() >> 4 & 1) && (inputs.at(1).low() >> 4 & 1));
	/* autofire: on a frame, off a frame */
	session.armAutofire(true);
	press("Down");
	session.armAutofire(false);
	CHECK(session.autofired.get() == "P1 Down" && session.stickyText.get() == "Held: P1 A Auto-P1 Down ");
	CHECK(advance(4));
	CHECK((inputs.at(2).low() >> 1 & 1) && !(inputs.at(3).low() >> 1 & 1) && (inputs.at(4).low() >> 1 & 1) && !(inputs.at(5).low() >> 1 & 1));
	CHECK((inputs.at(5).low() >> 4 & 1));
	/* on two, off one */
	session.autofireOn.set(2);
	session.run("toggleAutofire", {std::string("P1 Down")}, error);
	session.run("toggleAutofire", {std::string("P1 Down")}, error);
	CHECK(advance(3));
	CHECK((inputs.at(6).low() >> 1 & 1) && (inputs.at(7).low() >> 1 & 1) && !(inputs.at(8).low() >> 1 & 1));
	/* armed again, the held one lets go */
	session.armAutohold(true);
	press(keyA);
	session.armAutohold(false);
	CHECK(session.autoheld.get().empty());
	CHECK(session.run("clearAutohold", {}, error).has_value() && session.autofired.get().empty() && session.status.get() == "Autohold keys cleared");
	CHECK(advance(1));
	CHECK(inputs.at(9).low() == 0);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

/* A project's backup, the greenzone cleared, and the state history check,
 * as Chimera's TAStudio has them */
bool backupAndHistory(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-backup-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	std::string error;
	session.backupFolder.set((dir / "backup").string());
	CHECK(!session.run("saveBackup", {}, error));
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	const fs::path project = dir / "walker.chimeraProject";
	CHECK(session.run("saveProject", {project.string()}, error).has_value());
	CHECK(d.until([&] { return session.projectPath.get() == project.string() && session.hasProject.get(); }, 20));
	session.key("Down", true);
	for (int i = 0; i < 30; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 30; }, 20));
	session.key("Down", false);
	/* the backup: named for the project, the date and the time; the project's own file left as it is */
	const std::string before = readFile(project);
	const auto made = session.run("saveBackup", {}, error);
	std::string backup;
	CHECK(made.has_value() && fromValue(*made, backup));
	CHECK(d.until([&] { return session.status.get() == "Backup saved: " + backup; }, 20));
	CHECK(std::regex_match(fs::path(backup).filename().string(), std::regex("walker\\.\\d{4}-\\d\\d-\\d\\d \\d\\d\\.\\d\\d\\.\\d\\d\\.chimeraProject")));
	CHECK(fs::exists(backup) && fs::path(backup).parent_path() == dir / "backup");
	CHECK(readFile(project) == before && session.projectPath.get() == project.string());
	/* the backup is the project as it stood: its 30 frames */
	{
		const char *err = nullptr;
		ce_project *p = ce_project_open(backup.c_str(), &err);
		uint64_t len = 0;
		const char *log = p != nullptr ? ce_project_log_text(p, &len) : nullptr;
		int64_t lines = 0;
		for (uint64_t i = 0; log != nullptr && i < len; i++) lines += log[i] == '|' && (i == 0 || log[i - 1] == '\n') ? 1 : 0;
		CHECK(lines == 30);
		if (p != nullptr) ce_project_free(p);
	}
	/* the state history check: every state puts the machine back exactly */
	CHECK(session.run("checkStateHistory", {(dir / "integrity").string()}, error).has_value());
	CHECK(d.until([&] { return session.status.get().rfind("The state history check passed", 0) == 0; }, 60));
	std::printf("history: %s\n", session.status.get().c_str());
	CHECK(!fs::exists(dir / "integrity"));
	/* the greenzone cleared (issue 564): memory given back, but frame 0's
	 * state, the marker's and the machine's frame's kept, the machine where
	 * it was, and every state left still puts the machine back exactly */
	session.setMarkers({Marker{10, "kept", true}});
	const int64_t statesBefore = session.greenzoneStates.get();
	CHECK(statesBefore >= 30);
	CHECK(session.run("clearGreenzone", {}, error).has_value());
	CHECK(d.until([&] { return session.greenzoneStates.get() < statesBefore; }, 20));
	std::printf("Clear Greenzone: %lld states before, %lld after, the machine on frame %lld\n", static_cast<long long>(statesBefore),
		static_cast<long long>(session.greenzoneStates.get()), static_cast<long long>(session.frame.get()));
	CHECK(session.frame.get() == 30 && session.greenzoneStates.get() <= 4);
	CHECK(session.run("checkStateHistory", {(dir / "integrity").string()}, error).has_value());
	CHECK(d.until([&] { return session.status.get().rfind("The state history check passed", 0) == 0; }, 60));
	/* the marker's frame is a restore away: to frame 11, one frame run from it */
	session.run("seek", {int64_t{11}}, error);
	CHECK(d.until([&] { return session.frame.get() == 11; }, 20));
	CHECK(session.lastSeekFrames.get() == 1);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* The registers Lua's emu library reads and sets (a core's CPU Registers
 * window is its own now, issue 610): the synthetic core's eight registers,
 * frame counter and program counter */
bool scriptRegisters(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	RegistersViewModel debugger(d, session);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get() && session.hasRegisters.get(); }, 60));
	auto advance = [&](int64_t n) {
		const int64_t to = session.frame.get() + n;
		for (int64_t i = 0; i < n; i++) session.run("frameAdvance", {}, error);
		return d.until([&] { return session.frame.get() == to; }, 20) && (d.until([] { return false; }, 0.1), true);
	};
	CHECK(advance(3));
	/* the registers: read, and R0 set by hand (hex as text, or a number) */
	CHECK(debugger.run("refresh", {}, error) == Value(int64_t{10}));
	CHECK(debugger.registers()[0].name == "R0" && debugger.registers()[8].name == "Frame" && debugger.registers()[8].value == session.frame.get());
	/* the last instruction run, named as the program counter (issue 571) */
	CHECK(debugger.registers()[9].name == "PC" && debugger.run("roleRegister", {std::string("pc")}, error) == Value(std::string("PC")));
	CHECK(debugger.run("setRegister", {int64_t{0}, std::string("0x1F")}, error).has_value() && debugger.registers()[0].value == 31);
	CHECK(debugger.run("setRegister", {int64_t{0}, int64_t{7}}, error).has_value() && debugger.registers()[0].value == 7);
	std::string hex;
	CHECK(fromValue(debugger.rowLists()[0].model->cell(0, 2), hex) && hex == "00000007");
	CHECK(!debugger.run("setRegister", {int64_t{0}, std::string("seven")}, error) && error == "seven is not a number");
	CHECK(!debugger.run("setRegister", {int64_t{20}, int64_t{1}}, error));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

/* Chimera's Macro Tool: the entire movie and zones of it, a zone's own
 * columns, Overlay and Replace, saved as Chimera's .chimeraMacro and loaded
 * back, placed at a frame */
bool macroTool(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-macros-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	MacroToolViewModel tool(d, roll, session);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	auto advance = [&](int64_t n) {
		const int64_t to = session.frame.get() + n;
		for (int64_t i = 0; i < n; i++) session.run("frameAdvance", {}, error);
		return d.until([&] { return session.frame.get() == to && roll.frameCount.get() >= to; }, 20);
	};
	session.key("Down", true);
	CHECK(advance(3));
	session.key("Down", false);
	CHECK(advance(3));
	CHECK(tool.zones().size() == 1 && tool.zones()[0].name == "Entire Movie" && tool.zones()[0].length == 6);
	/* a zone of frames 0 to 2, carrying P1 Down alone (a group for the console, none, and one for P1, as Chimera writes it) */
	CHECK(tool.run("setZone", {int64_t{0}, int64_t{2}}, error) == Value(int64_t{1}) && tool.zones()[1].name == "Zone 1" && tool.unsavedCount.get() == 1);
	CHECK(!tool.run("setZone", {int64_t{0}, int64_t{9}}, error) && error == "Start and end frames must be inside the movie.");
	CHECK(!tool.run("setColumns", {int64_t{1}, std::string("Sideways")}, error) && error == "Sideways is not one of the movie's columns");
	CHECK(tool.run("setColumns", {int64_t{1}, std::string("P1 Down")}, error).has_value());
	const fs::path zoneFile = dir / "down.chimeraMacro";
	CHECK(tool.run("saveAs", {int64_t{1}, zoneFile.string()}, error).has_value() && tool.unsavedCount.get() == 0);
	std::vector<std::string> lines;
	{
		std::ifstream in(zoneFile);
		for (std::string line; std::getline(in, line);) lines.push_back(line);
	}
	CHECK(lines.size() == 7 && lines[0] == "P1 Down" && lines[3] == "False,True" && lines[4] == "||D|" && lines[6] == "||D|");
	/* the entire movie: the movie's own lines */
	const fs::path wholeFile = dir / "whole.chimeraMacro";
	CHECK(tool.run("saveAs", {int64_t{0}, wholeFile.string()}, error).has_value());
	{
		std::ifstream in(wholeFile);
		std::vector<std::string> w;
		for (std::string line; std::getline(in, line);) w.push_back(line);
		CHECK(w.size() == 10 && w[4] == inputs.lines(0, 0)[0] && w[9] == inputs.lines(5, 5)[0]);
	}
	/* placed at frame 4, over the frames there: Down from 4 to 6 (the movie grows by one) */
	CHECK(tool.run("place", {int64_t{1}, int64_t{4}}, error).has_value());
	CHECK(d.until([&] { return roll.frameCount.get() == 7; }, 10));
	CHECK(inputs.lines(4, 6)[0] == inputs.lines(0, 0)[0] && inputs.lines(4, 6)[2] == inputs.lines(0, 0)[0]);
	/* loaded back, put in before frame 0 rather than over it */
	CHECK(tool.run("load", {zoneFile.string()}, error) == Value(int64_t{2}) && tool.zones()[2].name == "down" && tool.zones()[2].length == 3);
	CHECK(tool.run("setReplace", {int64_t{2}, false}, error).has_value());
	CHECK(tool.run("place", {int64_t{2}, int64_t{0}}, error).has_value());
	CHECK(d.until([&] { return roll.frameCount.get() == 10; }, 10));
	CHECK(tool.zones()[0].length == 10);
	/* saved and loaded macros are Chimera's recent ones, shared with TAStudio's Recent Macros */
	CHECK(roll.recentMacros.get() == zoneFile.string() + "\n" + wholeFile.string());
	/* a macro of columns the movie lacks is refused, as Chimera's says */
	{
		std::ofstream(dir / "other.chimeraMacro") << "P2 Turbo\nOther\n3\nFalse,True\n|T|\n";
		CHECK(!tool.run("load", {(dir / "other.chimeraMacro").string()}, error) &&
			error.rfind("The selected macro is not compatible with the current emulator core.", 0) == 0);
	}
	CHECK(!tool.run("remove", {int64_t{0}}, error) && tool.run("remove", {int64_t{2}}, error).has_value() && tool.zones().size() == 2);
	/* review, 2026-10-26: a zone set after a removal is not named as one
	 * still there; the zone picked stays picked when one before it goes */
	CHECK(tool.run("setZone", {int64_t{0}, int64_t{1}}, error) == Value(int64_t{2}) && tool.zones()[2].name == "Zone 2");
	CHECK(tool.run("setZone", {int64_t{2}, int64_t{3}}, error) == Value(int64_t{3}) && tool.zones()[3].name == "Zone 3");
	tool.picked.set(3);
	CHECK(tool.run("remove", {int64_t{2}}, error).has_value() && tool.picked.get() == 2 && tool.zones()[2].name == "Zone 3");
	CHECK(tool.run("setZone", {int64_t{0}, int64_t{2}}, error) == Value(int64_t{3}) && tool.zones()[3].name == "Zone 4");
	/* another project opened: its movie's zones, not these */
	const int64_t opensBefore = session.opens.get();
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.opens.get() > opensBefore && session.isOpen.get(); }, 60));
	CHECK(tool.zones().size() == 1 && tool.zones()[0].whole);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* Chimera's Lua libraries over the view models: a script as Chimera would
 * write it - memory read and written in each size and order, the domains,
 * joypad.set held for the next frame, emu.frameadvance waiting for a frame
 * and going on after it, movie.getinput by full and by controller names,
 * registers, bit - and stopped, and Toggle Last Lua Script */
bool luaLibraries(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	RegistersViewModel debugger(d, session);
	GuiOverlayViewModel guiOverlay(d);
	HostInputViewModel hostInput(d, session);
	GamePropertiesViewModel gameProperties(d, session);
	FormsViewModel forms(d);
	CommViewModel comm(d, [] { return std::string("PNG bytes"); });
	SqlViewModel sql(d);
	LuaBridge lua;
	LuaConsoleViewModel console(d, lua);
	lua.add(session);
	lua.add(roll);
	lua.add(debugger);
	lua.add(console);
	lua.add(guiOverlay);
	lua.add(hostInput);
	lua.add(gameProperties);
	lua.add(forms);
	lua.add(comm);
	lua.add(sql);
	Connection formClicks = forms.clicked.connect([&lua](int64_t h) { lua.callHook("__chimera_forms_click", h); });
	Connection formCloses = forms.closed.connect([&lua](int64_t h) { lua.callHook("__chimera_forms_closed", h); });
	/* the person holds Z and the left and right buttons, the pointer at 12,34 */
	hostInput.key("Z", true);
	hostInput.key("X", true);
	hostInput.key("X", false);
	hostInput.mouseX.set(12);
	hostInput.mouseY.set(34);
	hostInput.mouseButtons.set(HostInputViewModel::kLeft | HostInputViewModel::kRight);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	/* System > "Loaded core: name (id)": the machine's id as the core names it */
	CHECK(session.systemId.get() == "Synth" && session.systemName.get() == "Synthetic Witness");
	auto said = [&](const std::string &start) {
		std::string found;
		RowModel *out = console.rowLists()[0].model;
		for (int64_t i = 0; i < out->rowCount(); i++)
		{
			std::string line;
			fromValue(out->cell(i, 0), line);
			/* console.log puts tabs between its values, as Chimera's */
			std::replace(line.begin(), line.end(), '\t', ' ');
			if (line.rfind(start, 0) == 0) found = line;
		}
		return found;
	};
	/* a database in the test's temporary folder: Lua's os.tmpname names one in a Windows drive's root */
	const std::string sqlDb = (std::filesystem::temp_directory_path() / ("chimera-test-sql-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db")).generic_string();
	console.run("openScript", {scriptFile(std::regex_replace(std::string(R"LUA(
console.log("start", emu.framecount(), emu.getcorename() ~= "")
mainmemory.write_u8(0x10, 0xAB)
console.log("u8", mainmemory.read_u8(0x10), mainmemory.read_s8(0x10), mainmemory.readbyte(0x10))
mainmemory.write_u16_be(0x20, 0x1234)
mainmemory.write_s32_le(0x30, -2)
console.log("sized", mainmemory.read_u16_be(0x20), mainmemory.read_u16_le(0x20), mainmemory.read_s32_le(0x30), mainmemory.read_u32_le(0x30), mainmemory.read_u24_be(0x20))
local r = mainmemory.readbyterange(0x20, 2)
local a = mainmemory.read_bytes_as_array(0x20, 2)
console.log("tables", r[0], r[1], a[1], a[2], memory.getmemorydomainlist()[0] == mainmemory.getname(), memory.getmemorydomainsize() > 0)
mainmemory.writefloat(0x40, 1.5, false)
console.log("float", mainmemory.readfloat(0x40, false))
mainmemory.write_s64_le(0x48, -3)
mainmemory.writedouble(0x50, 440.0, true)
console.log("eight", mainmemory.read_s64_le(0x48), mainmemory.read_u64_le(0x48) == -3, mainmemory.read_u32_le(0x48), mainmemory.readdouble(0x50, true), mainmemory.read_u8(0x50))
local id = memorysavestate.savecorestate()
mainmemory.write_u8(0x10, 0x55)
memorysavestate.loadcorestate(id)
console.log("state", type(id), mainmemory.read_u8(0x10), pcall(memorysavestate.loadcorestate, "nothing"))
memorysavestate.removestate(id)
local held, mouse = input.get(), input.getmouse()
console.log("input", held["Z"], held["WMouse L"], held["WMouse R"], held["X"] == nil, held["WMouse M"] == nil, mouse.X, mouse.Y, mouse.Left, mouse.Middle, mouse.Right, input.get_pressed_axes()["WMouse Y"])
local names = game.list()
game.set("Steps", 0x01020304)
console.log("game", #names, names[1], names[4], game.describe("Steps").type, game.describe("Steps").size, mainmemory.read_u8(4), mainmemory.read_u8(7), game.get("Steps"), game.get("Nope") == nil, game.describe("Nope") == nil, type(game.describe("Status").label), game.set("Nope", 1))
game.set("Steps", 0)
local form = forms.newform(200, 100, "Test", function() userdata.set("closed", true) end)
local button = forms.button(form, "Go", function() userdata.set("clicked", (userdata.get("clicked") or 0) + 1) end, 1, 2)
local box = forms.textbox(form, "abc")
local tick = forms.checkbox(form, "Tick")
local pick = forms.dropdown(form, {"b", "a"})
local pic = forms.pictureBox(form, 0, 0, 50, 50)
forms.clear(pic, "white")
forms.drawLine(pic, 0, 0, 10, 10, "red")
forms.refresh(pic)
forms.setproperty(button, "Width", 90)
console.log("forms", form > 0, forms.gettext(box), forms.gettext(pick), forms.getproperty(button, "Left"), forms.getproperty(button, "Width"), forms.ischecked(tick), forms.button(12345, "x"), forms.createcolor(1, 2, 3, 4))
-- short: a Mac allows 31 characters in a shared memory name, with the suffixes below and the slash
local shared = "ct-" .. tostring(os.time()) .. "-" .. tostring(math.random(1, 1000000))
comm.mmfSetFilename(shared .. "-shot")
mainmemory.write_bytes_as_array(0x60, {9, 8, 7})
comm.mmfCopyFromMemory(shared .. "-ram", 0x60, 3)
mainmemory.write_bytes_as_array(0x70, {0, 0, 0})
comm.mmfCopyToMemory(shared .. "-ram", 0x70, 3)
console.log("comm", comm.mmfWrite(shared, "hello"), comm.mmfRead(shared, 5), comm.mmfWriteBytes(shared .. "-b", {1, 2, 3}), comm.mmfReadBytes(shared .. "-b", 3)[2],
	mainmemory.read_u8(0x71), comm.mmfScreenshot(), comm.mmfRead(comm.mmfGetFilename(), 9), pcall(comm.mmfRead, shared .. "-none", 4))
console.log("sharedname", shared)
local db = __CHIMERA_TEST_DB__
console.log("sqlbefore", SQL.writecommand("create table t (x integer)"), SQL.readcommand("select 1"))
local created, opened = SQL.createdatabase(db), SQL.opendatabase(db)
local made = SQL.writecommand("create table rewards (ID integer primary key, action varchar(20), score real)")
SQL.writecommand("insert into rewards (action, score) values ('jump', 1.5)")
SQL.writecommand("insert into rewards (action, score) values ('run', null)")
local rows = SQL.readcommand("select * from rewards")
console.log("sql", created, opened, made, rows["ID 0"], rows["action 1"], rows["score 0"], rows["score 1"], SQL.readcommand("select * from rewards where ID = 9"), SQL.writecommand("nonsense"))
os.remove(db) os.remove(db .. "-wal") os.remove(db .. "-shm")
userdata.set("lives", 3)
userdata.set("name", "walker")
console.log("userdata", userdata.get("lives"), userdata.containskey("name"), #userdata.get_keys(), userdata.remove("lives"), userdata.get("lives"), userdata.remove("lives"), select(2, pcall(userdata.set, "t", {})):find("Invalid type for userdata") ~= nil)
joypad.set({["P1 Down"] = true})
gui.drawRectangle(1, 2, 3, 4, 0xFFFF0000)
gui.text(5, 6, 'say "hi"', "yellow", "topright")
gui.addmessage("from the script")
emu.frameadvance()
local f = emu.framecount() - 1
console.log("after", emu.framecount(), movie.getinput(f)["P1 Down"], movie.getinput(f, 1)["Down"], movie.getinput(f)["P1 Up"])
console.log("regs", emu.getregister("Frame") == emu.framecount(), bit.band(0xF0, 0x3C), bit.lshift(1, 4), bit.check(5, 2))
emu.setregister("R1", 99)
console.log("set", emu.getregister("R1"))
emu.frameadvance()
console.log("again", emu.framecount())
joypad.setfrommnemonicstr("00007\t|...R....|")
mainmemory.write_bytes_as_array(0x50, {0x61, 0x62, 0x63})
console.log("hash", mainmemory.hash_region(0x50, 3), memory.hash_region(0x50, 0, "RAM"), pcall(mainmemory.hash_region, -1, 2))
emu.frameadvance()
console.log("entry", movie.getinput(emu.framecount() - 1)["P1 Right"], movie.getinput(emu.framecount() - 1)["P1 Up"], (select(2, pcall(joypad.setaxis, "Stick", 5))):find("no analog control") ~= nil)
while true do emu.frameadvance() end
)LUA"), std::regex("__CHIMERA_TEST_DB__"), "\"" + sqlDb + "\""), "libraries")}, error);
	CHECK(console.running.get() && console.summary.get() == "1 script (1 active, 0 paused)");
	CHECK_TEXT(said("start "), "start 0 True");
	CHECK_TEXT(said("u8 "), "u8 171 -85 171");
	CHECK_TEXT(said("sized "), "sized 4660 13330 -2 4294967294 1192960");
	/* 8 bytes and a double (issue 474): a Lua integer has 64 bits with a sign; 440.0's first byte, big-endian, is 0x40 */
	CHECK_TEXT(said("eight "), "eight -3 True 4294967293 440 64");
	CHECK_TEXT(said("tables "), "tables 18 52 18 52 True True");
	CHECK_TEXT(said("float "), "float 1.5");
	CHECK_TEXT(said("state "), "state string 171 False no state nothing in memory");
	CHECK_TEXT(said("input "), "input True True True True True 12 34 True False True 34");
	CHECK_TEXT(said("game "), "game 17 Status Steps u32 4 4 1 16909060 True True string False");
	CHECK_TEXT(said("forms "), "forms True abc a 1 90 False 0 67174915");
	CHECK_TEXT(said("sqlbefore "), "sqlbefore Database not open. Database not open.");
	CHECK_TEXT(said("sql "), "sql Database Created Successfully Database Opened Successfully Command ran successfully 1 run 1.5 nil No rows found near \"nonsense\": syntax error");
	CHECK(said("comm ").rfind("comm 5 hello 3 3 8 9 PNG bytes False ", 0) == 0 && said("comm ").find("there is no memory-mapped file") != std::string::npos);
	/* the shared memory made, let go (the script runs again below: that run's too, at the end) */
	auto unshare = [&] {
		if (const std::string name = said("sharedname "); name.size() > 11)
			for (const char *suffix : {"", "-b", "-ram", "-shot"})
			{
#ifndef _WIN32
				shm_unlink(("/" + name.substr(11) + suffix).c_str());
#else
				/* Windows lets a mapping go with its last handle */
				(void)suffix;
#endif
			}
	};
	unshare();
	{
		/* the window's: the button clicked twice, the check box ticked, the form closed */
		RowModel &controls = *forms.rowLists()[1].model;
		int64_t button = 0, tick = 0, pic = 0;
		std::string shapes;
		for (int64_t i = 0; i < controls.rowCount(); i++)
		{
			std::string kind;
			int64_t h = 0;
			fromValue(controls.cell(i, 2), kind);
			fromValue(controls.cell(i, 0), h);
			if (kind == "button") button = h;
			if (kind == "checkbox") tick = h;
			if (kind == "picturebox")
			{
				pic = h;
				fromValue(controls.cell(i, 15), shapes);
			}
		}
		CHECK(button > 0 && tick > 0 && pic > 0 && shapes.find("\"k\":\"line\"") != std::string::npos);
		forms.run("click", {button}, error);
		forms.run("click", {button}, error);
		forms.run("setChecked", {tick, true}, error);
		forms.run("closed", {forms.rowLists()[0].model->cell(0, 0)}, error);
		CHECK(forms.rowLists()[0].model->rowCount() == 0 && controls.rowCount() == 0);
		/* Chimera's --userdata pairs, read as Chimera reads them */
		{
			std::string why2;
			CHECK(lua.run("__chimera_userdata_pair('n', '-1234') __chimera_userdata_pair('f', '12.5') __chimera_userdata_pair('b', 'true') "
						  "__chimera_userdata_pair('big', '9999999999') __chimera_userdata_pair('s', 'walker') "
						  "console.log('pairs', math.type(userdata.get('n')), userdata.get('n'), userdata.get('f'), type(userdata.get('b')), "
						  "math.type(userdata.get('big')), userdata.get('s'))", "pairs", why2));
			CHECK_TEXT(said("pairs "), "pairs integer -1234 12.5 boolean float walker");
		}
		/* the script's functions ran: two clicks, and the form's close */
		std::string why;
		CHECK(lua.run("console.log('callbacks', userdata.get('clicked'), userdata.get('closed'))", "check", why));
		CHECK_TEXT(said("callbacks "), "callbacks 2 True");
	}
	CHECK(said("game.set: ").find("Nope") != std::string::npos);
	CHECK_TEXT(said("userdata "), "userdata 3 True 2 True nil False True");
	CHECK(session.readDomain("RAM").at(0x10) == 0xAB);
	/* the drawings of the frame to come, for the window to draw over the picture */
	{
		const std::string shapes = guiOverlay.shapes.get();
		for (const char *part : {"\"k\":\"rect\"", "\"x\":1", "\"h\":4", "\"line\":\"#FFFF0000\"", "\"k\":\"screentext\"",
				 "\"text\":\"say \\u0022hi\\u0022\"", "\"anchor\":\"topright\""})
			CHECK(shapes.find(part) != std::string::npos);
		CHECK(shapes.front() == '[' && guiOverlay.message.get() == "from the script");
	}
	/* waiting for a frame: nothing more yet */
	CHECK(said("after ").empty());
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 1; }, 20));
	console.frameDone();
	CHECK_TEXT(said("after "), "after 1 True True False");
	/* a new frame, nothing drawn on it */
	CHECK(guiOverlay.shapes.get() == "[]");
	CHECK_TEXT(said("regs "), "regs True 48 16 True");
	CHECK_TEXT(said("set "), "set 99");
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 2; }, 20));
	console.frameDone();
	CHECK_TEXT(said("again "), "again 2");
	CHECK(said("hash ").rfind("hash BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD "
							  "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855 False", 0) == 0);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 3; }, 20));
	console.frameDone();
	CHECK_TEXT(said("entry "), "entry True False True");
	/* stopped (Toggle, on every script when none is selected); Toggle Last Lua Script runs it again, and stops it again */
	CHECK(console.running.get() && console.run("toggle", {}, error).has_value() && !console.running.get());
	CHECK(console.run("toggleLast", {}, error) == Value(true) && console.run("toggleLast", {}, error) == Value(false));
	/* a script error is said, and the script let go */
	console.run("openScript", {scriptFile("emu.frameadvance()\nerror('on purpose')", "fails")}, error);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 4; }, 20));
	console.frameDone();
	CHECK(said("script stopped: ").find("on purpose") != std::string::npos && !console.running.get());
	/* the review's fixes (2026-10-26), each as Chimera's library answers: the
	 * system's id, 0 for a register not there, 32-bit bit operations and a
	 * shift modulo 32, false for a file that is no project, nothing past the
	 * movie, a byte table from [0]; a fraction written as its whole part, a
	 * form's onClose run when its script closes it, no waiting inside an
	 * event callback, and joypad.set taking 1 for pressed */
	console.run("openScript", {scriptFile(R"LUA(
console.log("review", emu.getcorename(), emu.getregister("NOPE"), bit.bor(-1, 0), bit.lshift(1, 32), client.openproject("/no/such.chimeraProject"), movie.getinput(1000000000) == nil, bizstring.decode({[0] = 65, [1] = 66}))
mainmemory.write_u8(0x50, 3.5)
local closed = false
local f = forms.newform(100, 100, "t", function() closed = true end)
forms.destroy(f)
local inCallback
event.onframeend(function() if inCallback == nil then inCallback = pcall(emu.frameadvance) end end)
joypad.set({A = 1}, 1)
emu.frameadvance()
console.log("review2", mainmemory.read_u8(0x50), closed, inCallback, movie.getinput(emu.framecount() - 1, 1)["A"])
)LUA", "review")}, error);
	/* run to its first wait as it opens: no frame has passed yet */
	CHECK_TEXT(said("review "), "review Synth 0 4294967295 1 False True AB");
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 5; }, 20));
	console.frameDone();
	CHECK_TEXT(said("review2 "), "review2 3 True False True");
	unshare();
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

/* Chimera's greenzone budgets: every project's, and a project's own kept
 * beside its cache, each taking effect when the machine opens */
bool greenzoneBudgets(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-budgets-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	std::string error;
	session.cacheFolder.set((dir / "cache").string());
	session.greenzoneBudgetMb.set(10);
	CHECK(session.greenzoneBudgetMb.get() == 64);
	session.greenzoneBudgetMb.set(512);
	session.greenzoneNearStride.set(40);
	CHECK(session.greenzoneNearStride.get() == 32);
	session.greenzoneNearStride.set(3);
	session.compileCacheRoot.set((dir / "code").string());
	CHECK(!session.run("setProjectBudgets", {int64_t{256}, int64_t{2}}, error));
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get() && session.budgetMbApplied.get() == 512 && session.nearStrideApplied.get() == 3; }, 60));
	/* the budget the greenzone works to now is the one applied, as long as
	 * memory never ran out (issue 577: a halved one is said in the status line);
	 * it is read after each frame */
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.greenzoneBudgetNowMb.get() == 512; }, 10));
	/* a core that compiles nothing keeps no compiled code */
	CHECK(session.compileCacheDir.get().empty() && (ce_cache_dir_get() == nullptr || *ce_cache_dir_get() == '\0') && !fs::exists(dir / "code"));
	const fs::path project = dir / "walker.chimeraProject";
	CHECK(session.run("saveProject", {project.string()}, error).has_value());
	CHECK(d.until([&] { return session.projectPath.get() == project.string() && session.hasProject.get(); }, 20));
	const fs::path budgets = dir / "cache" / session.projectId.get() / "budgets.json";
	CHECK(!session.run("setProjectBudgets", {int64_t{10}, int64_t{2}}, error));
	CHECK(session.run("setProjectBudgets", {int64_t{256}, int64_t{2}}, error).has_value());
	CHECK(session.projectBudgetMb.get() == 256 && fs::exists(budgets));
	CHECK(readFile(budgets) == R"({"memoryMb": 256, "maxNearStride": 2})");
	auto reopen = [&] {
		const int64_t was = session.opens.get();
		session.run("openProject", {project.string(), std::string(package)}, error);
		return d.until([&] { return session.opens.get() > was && session.isOpen.get(); }, 30) && (d.until([] { return false; }, 0.1), true);
	};
	/* the project's own, once it opens again */
	CHECK(reopen() && session.budgetMbApplied.get() == 256 && session.nearStrideApplied.get() == 2 && session.projectBudgetMb.get() == 256);
	/* none: the file goes, every project's apply */
	CHECK(session.run("setProjectBudgets", {int64_t{0}, int64_t{0}}, error).has_value() && !fs::exists(budgets));
	CHECK(reopen() && session.budgetMbApplied.get() == 512 && session.nearStrideApplied.get() == 3 && session.projectBudgetMb.get() == 0);
	/* the closeness alone: the memory stays every project's */
	CHECK(session.run("setProjectBudgets", {int64_t{0}, int64_t{8}}, error).has_value());
	CHECK(reopen() && session.budgetMbApplied.get() == 512 && session.nearStrideApplied.get() == 8);
	/* changed while the project is open, applied at once, not at the next
	 * opening (owner, 2026-11-07, issue 543): the project's own, none again,
	 * and every project's */
	CHECK(session.run("setProjectBudgets", {int64_t{256}, int64_t{2}}, error).has_value());
	CHECK(d.until([&] { return session.budgetMbApplied.get() == 256 && session.nearStrideApplied.get() == 2; }, 10));
	CHECK(session.run("setProjectBudgets", {int64_t{0}, int64_t{0}}, error).has_value());
	CHECK(d.until([&] { return session.budgetMbApplied.get() == 512 && session.nearStrideApplied.get() == 3; }, 10));
	session.greenzoneBudgetMb.set(1024);
	session.greenzoneNearStride.set(5);
	CHECK(d.until([&] { return session.budgetMbApplied.get() == 1024 && session.nearStrideApplied.get() == 5; }, 10));
	/* a budget raised by hand is the one worked to, and a lowered one is not
	 * taken for memory running out */
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.greenzoneBudgetNowMb.get() == 1024; }, 10));
	session.greenzoneBudgetMb.set(512);
	session.greenzoneNearStride.set(3);
	CHECK(d.until([&] { return session.budgetMbApplied.get() == 512 && session.nearStrideApplied.get() == 3; }, 10));
	/* a project that reopens its tool windows (issue 587): what the window says
	 * is open is kept beside the project's cache while the switch is on, and
	 * given back when the project opens again; off, the file goes and nothing
	 * is given back */
	{
		const fs::path windows = dir / "cache" / session.projectId.get() / "windows.json";
		const std::string layout = R"({"tools": ["ramWatch", "luaConsole"], "ramWatchFile": "/watches/a.wch", "luaScripts": ["/scripts/b.lua"]})";
		json::Json parsed;
		CHECK(json::parse(layout, parsed, error));
		const std::string written = json::write(parsed);
		CHECK(session.run("windowsNow", {layout}, error).has_value() && !fs::exists(windows));
		CHECK(session.run("setReopenWindows", {true}, error).has_value() && session.reopenWindows.get());
		CHECK(d.until([&] { return fs::exists(windows); }, 10));
		CHECK(reopen() && session.reopenWindows.get() && session.windowsKept.get() == written);
		/* a window opened since is kept too */
		const std::string more = R"({"tools": ["ramWatch", "luaConsole", "hexEditor"], "ramWatchFile": "", "luaScripts": []})";
		json::Json moreParsed;
		CHECK(json::parse(more, moreParsed, error));
		CHECK(session.run("windowsNow", {more}, error).has_value());
		CHECK(d.until([&] { return readFile(windows).find("hexEditor") != std::string::npos; }, 10));
		CHECK(reopen() && session.windowsKept.get() == json::write(moreParsed));
		CHECK(session.run("setReopenWindows", {false}, error).has_value() && !session.reopenWindows.get());
		CHECK(d.until([&] { return !fs::exists(windows); }, 10));
		CHECK(reopen() && !session.reopenWindows.get() && session.windowsKept.get().empty());
	}
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.greenzoneBudgetNowMb.get() == 512; }, 10));
	CHECK(session.status.get().find("memory") == std::string::npos);
	/* Chimera's Stop Movie under TAStudio: a new project of the same game and
	 * settings with an empty movie, written nowhere until its first save (a
	 * game never runs alone: owner, 2026-10-26) */
	{
		for (int i = 0; i < 4; i++) session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return inputs.size() >= 4; }, 20));
		const int64_t was = session.opens.get();
		CHECK(session.run("stopMovie", {}, error).has_value());
		CHECK(d.until([&] { return session.opens.get() > was && session.isOpen.get() && session.hasProject.get(); }, 30));
		CHECK(session.projectPath.get().empty() && inputs.size() == 0 && session.gameName.get() == "walker");
		CHECK(session.projectTitle.get() == "walker" && session.coreName.get() == "Synth");
		CHECK(!session.run("saveProject", {}, error) && error.find("has not been saved yet") != std::string::npos);
	}
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* Chimera's Customize window: "start paused" (ticked at first) holds every
 * project opened, a restart running as the last was left (owner,
 * 2026-11-02); unticked, a machine opened runs unless the person paused the
 * last one; nothing else pauses it; scripts while turbo is held only when
 * asked */
bool customizeOptions(const char *package, const char *rom)
{
	std::string error;
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		session.turboSeek.set(true);
		CustomizeViewModel customize(d, session);
		CHECK(customize.startPaused.get());
		customize.startPaused.set(false);
		auto openOne = [&] {
			const int64_t was = session.opens.get();
			openGame(session, package, std::string(rom), error);
			return d.until([&] { return session.opens.get() > was && session.isOpen.get(); }, 60);
		};
		auto settled = [&](bool running) {
			d.until([] { return false; }, 0.3);
			return session.running.get() == running;
		};
		/* the first runs; paused, the next waits; played, the next runs */
		CHECK(openOne() && settled(true));
		session.run("pause", {}, error);
		CHECK(settled(false));
		CHECK(openOne() && settled(false));
		session.run("play", {}, error);
		CHECK(settled(true));
		CHECK(openOne() && settled(true));
		/* nothing pauses it but the person: no menu (the window has no such
		 * call any more) and not the window going behind another (owner,
		 * 2026-10-24) */
		CHECK(!customize.run("menuOpened", {}, error).has_value() && !customize.get("runInBackground").has_value() &&
			!customize.get("pauseWhenMenuActivated").has_value());
		session.windowActive.set(false);
		CHECK(settled(true));
		session.windowActive.set(true);
		CHECK(settled(true));
		/* paused by the person while behind: in front again, it stays paused */
		session.windowActive.set(false);
		session.run("pause", {}, error);
		CHECK(settled(false));
		session.windowActive.set(true);
		CHECK(settled(false));
		/* scripts while turbo is held */
		CHECK(customize.luaRunsNow());
		session.holdTurbo(true);
		CHECK(customize.luaRunsNow());
		customize.luaDuringTurbo.set(false);
		CHECK(!customize.luaRunsNow());
		session.holdTurbo(false);
		CHECK(customize.luaRunsNow());
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	/* "start paused", as it is at first: every project opened waits, even
	 * after the last one ran; the same project started again runs as it was
	 * left */
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		session.turboSeek.set(true);
		CustomizeViewModel customize(d, session);
		auto settled = [&](bool running) {
			d.until([] { return false; }, 0.3);
			return session.running.get() == running;
		};
		auto openOne = [&] {
			const int64_t was = session.opens.get();
			openGame(session, package, std::string(rom), error);
			return d.until([&] { return session.opens.get() > was && session.isOpen.get(); }, 60);
		};
		CHECK(openOne() && settled(false) && !session.restarted.get());
		session.run("play", {}, error);
		CHECK(settled(true));
		/* started again: it runs on */
		{
			const int64_t was = session.opens.get();
			session.run("restart", {}, error);
			CHECK(d.until([&] { return session.opens.get() > was && session.isOpen.get(); }, 60));
			CHECK(session.restarted.get() && settled(true));
		}
		/* another project, opened while this one runs: it waits */
		CHECK(openOne() && settled(false) && !session.restarted.get());
		/* a run nobody watches (--headless): nobody to press Play, so a
		 * project opened while the last one ran runs */
		session.run("play", {}, error);
		CHECK(settled(true));
		customize.setUnattended(true);
		CHECK(openOne() && settled(true));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	return true;
}

/* Work a crash left behind, as Chimera keeps it: a
 * copy every so many seconds while there are unsaved changes (every second
 * here; crashCopySeconds, issue 746) and a journal
 * the engine writes every change to the movie into as it is made, the
 * markers and branches beside it, all gone when the project is saved or let
 * go; one whose writer no longer runs is rebuilt as a copy among the backups
 * and offered when the project opens again, its answer opening that work
 * unsaved or the project as saved */
/* A copy of a recovery folder as a crash would leave it, taken while its
 * writer still runs: a file being replaced is written as "<name>.new" and
 * renamed over the old one, so a ".new" can vanish between listing and
 * copying (seen on macOS CI: fs::copy threw and the test binary aborted).
 * Such a file is a write in flight, which a crash would not have finished
 * either, so it is left out; any other file that goes in between is too. */
static void copyAsCrashed(const std::filesystem::path &from, const std::filesystem::path &to)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	fs::create_directories(to, ec);
	for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec))
	{
		const fs::path rel = fs::relative(it->path(), from, ec);
		if (ec) { ec.clear(); continue; }
		if (it->is_directory(ec)) { fs::create_directories(to / rel, ec); ec.clear(); continue; }
		if (it->path().extension() == ".new") continue;
		std::error_code copyError;
		fs::copy_file(it->path(), to / rel, fs::copy_options::overwrite_existing, copyError);
	}
}

bool crashRecovery(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-recovery-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	/* the copy's write held open while `hold` is set, 60 s at the most */
	std::atomic<bool> hold{false}, held{false};
	SessionViewModel session(d, inputs);
	session.beforeRecoveryWrite = [&hold, &held] {
		for (int i = 0; hold && i < 6000; i++)
		{
			held = true;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		held = false;
	};
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	session.backupFolder.set((dir / "backup").string());
	session.recoveryFolder.set((dir / "recovery").string());
	session.crashCopySeconds.set(1);
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	session.recordingMode.set(true);
	session.key("Down", true);
	for (int i = 0; i < 5; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 5; }, 20));
	const fs::path project = dir / "walker.chimeraProject";
	CHECK(session.run("saveProject", {project.string()}, error).has_value());
	CHECK(d.until([&] { return session.projectPath.get() == project.string() && !session.unsaved.get(); }, 20));
	const fs::path kept = dir / "recovery" / session.projectId.get();
	CHECK(!session.projectId.get().empty());
	auto advance = [&](int64_t to) {
		while (session.frame.get() < to)
		{
			session.run("frameAdvance", {}, error);
			const int64_t was = session.frame.get();
			d.until([&] { return session.frame.get() > was; }, 20);
		}
		return session.frame.get() == to;
	};
	auto lines = [](const fs::path &file) {
		const char *err = nullptr;
		ce_project *p = ce_project_open(file.string().c_str(), &err);
		uint64_t len = 0;
		const char *log = p != nullptr ? ce_project_log_text(p, &len) : nullptr;
		int64_t n = 0;
		for (uint64_t i = 0; log != nullptr && i < len; i++) n += log[i] == '|' && (i == 0 || log[i - 1] == '\n') ? 1 : 0;
		if (p != nullptr) ce_project_free(p);
		return n;
	};
	auto markers = [](const fs::path &file) {
		const char *err = nullptr;
		ce_project *p = ce_project_open(file.string().c_str(), &err);
		std::string all;
		for (int32_t i = 0; p != nullptr && i < ce_project_marker_count(p); i++)
			all += std::to_string(ce_project_marker_frame(p, i)) + ":" + ce_project_marker_text(p, i) + ";";
		if (p != nullptr) ce_project_free(p);
		return all;
	};
	/* the movie the journal ends on, which a crash now would give back */
	auto journaled = [](const fs::path &kept) {
		ce_movie_log *log = ce_movie_log_new();
		const int64_t n = ce_movie_log_journal_replay(log, (kept / "work.journal").string().c_str()) >= 0 ? ce_movie_log_count(log) : -1;
		ce_movie_log_free(log);
		return n;
	};
	/* changes not saved: kept at once, and who kept them said */
	CHECK(advance(20) && session.unsaved.get());
	CHECK(d.until([&] { return fs::exists(kept / "snapshot.chimeraProject") && fs::exists(kept / "session.json") &&
		fs::exists(kept / "work.journal"); }, 10));
	CHECK(readFile(kept / "session.json").find("\"processId\": " + std::to_string(currentProcessId())) != std::string::npos);
	/* the whole project at the first change, then every second the rest of
	 * it, no movie in it: what came since is the journal's (issue 746) */
	CHECK(d.until([&] { return journaled(kept) == 20 && fs::exists(kept / "details.chimeraProject"); }, 10));
	CHECK(lines(kept / "snapshot.chimeraProject") > 0 && lines(kept / "snapshot.chimeraProject") <= 20 &&
		lines(kept / "details.chimeraProject") == 0);
#ifndef _WIN32
	/* the record of who keeps it is put in place whole each time, as the
	 * snapshot is: another file, never the one there cut short and written
	 * again (a copy taken meanwhile found it empty) */
	auto fileId = [](const fs::path &f) {
		struct stat st {};
		return ::stat(f.c_str(), &st) == 0 ? static_cast<uint64_t>(st.st_ino) : uint64_t{0};
	};
	const uint64_t recordBefore = fileId(kept / "session.json");
#endif
	CHECK(advance(25));
	CHECK(d.until([&] { return journaled(kept) == 25; }, 10));
#ifndef _WIN32
	CHECK(recordBefore != 0 && d.until([&] { return fileId(kept / "session.json") != recordBefore; }, 10));
#endif
	/* it is written on a thread of its own (issue 696): held open, the machine
	 * runs on, and the last whole one stays in place */
	hold = true;
	CHECK(advance(26) && d.until([&] { return held.load(); }, 10));
	{
		std::error_code before, after;
		const fs::file_time_type was = fs::last_write_time(kept / "details.chimeraProject", before);
		CHECK(advance(27) && held && fs::last_write_time(kept / "details.chimeraProject", after) == was && !before && !after &&
			lines(kept / "details.chimeraProject") == 0);
	}
	/* saved while it is being written: the save waits for it, and what it
	 * wrote is let go with the rest and does not come back */
	session.run("saveProject", {}, error);
	d.until([] { return false; }, 0.5);
	CHECK(held && session.unsaved.get() && fs::exists(kept));
	hold = false;
	/* saved: let go */
	CHECK(d.until([&] { return !session.unsaved.get(); }, 20));
	CHECK(d.until([&] { return !fs::exists(kept); }, 10));
	d.until([] { return false; }, 0.5);
	CHECK(!held && !fs::exists(kept) && lines(project) == 27);
	/* more work, and a crash: the folder as it stood, put back after a clean
	 * close took it, its writer a process that has ended. What was done after
	 * the last snapshot - two frames and a marker - is in the journal */
	CHECK(advance(30));
	CHECK(d.until([&] { return journaled(kept) == 30 && fs::exists(kept / "details.chimeraProject"); }, 10));
	CHECK(advance(32) && roll.run("addMarker", {int64_t{31}, std::string("late")}, error).has_value());
	d.until([] { return false; }, 0.2);
	CHECK(lines(kept / "snapshot.chimeraProject") < 32 && markers(kept / "snapshot.chimeraProject").empty());
	/* The crash is the folder copied as it is at that moment. The journal
	 * is started at once and the whole project (snapshot.chimeraProject) is
	 * written after it on a thread of its own, so a copy taken too soon has
	 * no snapshot (issue 746). The steps below put this copy back expecting
	 * a snapshot in it: each waits for one before the crash, and a copy
	 * without one fails here rather than further on. */
	auto crashed = [&](const fs::path &aside) {
		fs::remove_all(aside);
		copyAsCrashed(kept, aside);
		const bool whole = fs::exists(aside / "snapshot.chimeraProject");
		session.run("close", {}, error);
		const bool closed = d.until([&] { return !session.isOpen.get(); }, 20);
		const bool letGo = !fs::exists(kept);
		fs::copy(aside, kept, fs::copy_options::recursive);
		std::string record = readFile(kept / "session.json");
		const std::string own = "\"processId\": " + std::to_string(currentProcessId());
		const size_t at = record.find(own);
		if (at == std::string::npos) return false;
		record.replace(at, own.size(), "\"processId\": 2147483000");
		std::ofstream(kept / "session.json", std::ios::binary | std::ios::trunc) << record;
		return whole && closed && letGo;
	};
	CHECK(crashed(dir / "aside"));
	/* the project opened again: the work rebuilt among the backups, offered, the open waiting */
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return !session.recoveredCopy.get().empty(); }, 20));
	const fs::path copy = session.recoveredCopy.get();
	CHECK(!session.isOpen.get() && !session.hasProject.get() && !fs::exists(kept));
	CHECK(copy.parent_path() == dir / "backup" && fs::exists(copy) && lines(copy) == 32);
	CHECK(markers(copy) == "31:late;");
	CHECK(std::regex_match(copy.filename().string(), std::regex("walker\\.recovered \\d{4}-\\d\\d-\\d\\d \\d\\d\\.\\d\\d\\.\\d\\d\\.chimeraProject")));
	CHECK(std::regex_match(session.recoveredUpTo.get(), std::regex("\\d\\d:\\d\\d:\\d\\d")));
	{
		/* the copy is named for that time */
		std::string dotted = session.recoveredUpTo.get();
		std::replace(dotted.begin(), dotted.end(), ':', '.');
		CHECK(copy.filename().string().find(" " + dotted + ".chimeraProject") != std::string::npos);
	}
	CHECK(lines(project) == 27);
	/* yes: that work, under the project's own name, unsaved; saving writes it there */
	CHECK(session.run("recoverWork", {true}, error).has_value());
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 30));
	CHECK(session.recoveredCopy.get().empty() && session.projectPath.get() == project.string());
	CHECK(d.until([&] { return roll.frameCount.get() == 32 && session.unsaved.get(); }, 20));
	CHECK(roll.markerCount.get() == 1);
	CHECK(session.status.get() == "The recovered work is open, not saved yet: saving writes it to " + project.string());
	/* it is kept against the next crash at once */
	CHECK(d.until([&] { return fs::exists(kept / "snapshot.chimeraProject"); }, 10));
	session.run("saveProject", {}, error);
	CHECK(d.until([&] { return !session.unsaved.get() && !fs::exists(kept); }, 20));
	CHECK(lines(project) == 32 && markers(project) == "31:late;" && fs::exists(copy));
	CHECK(!session.run("recoverWork", {true}, error) && error == "no recovered work is waiting");
	/* no: the project as it was saved, the copy left where it is */
	session.run("seek", {int64_t{32}}, error);
	CHECK(d.until([&] { return session.frame.get() == 32; }, 20));
	CHECK(advance(35));
	CHECK(d.until([&] { return journaled(kept) == 35 && fs::exists(kept / "snapshot.chimeraProject"); }, 10));
	CHECK(crashed(dir / "aside"));
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return !session.recoveredCopy.get().empty(); }, 20));
	const fs::path second = session.recoveredCopy.get();
	CHECK(second != copy && fs::exists(second) && lines(second) == 35);
	CHECK(session.run("recoverWork", {false}, error).has_value());
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 30));
	CHECK(d.until([&] { return roll.frameCount.get() == 32; }, 20));
	CHECK(!session.unsaved.get() && fs::exists(second) && !fs::exists(kept));
	/* a folder whose writer still runs is another window's work: not offered, not taken */
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	fs::copy(dir / "aside", kept, fs::copy_options::recursive);
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 30));
	CHECK(session.recoveredCopy.get().empty() && fs::exists(kept / "snapshot.chimeraProject"));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* kept before the project was last saved: nothing in it the project lacks, so it goes */
	fs::remove_all(kept);
	fs::copy(dir / "aside", kept, fs::copy_options::recursive);
	{
		std::string record = readFile(kept / "session.json");
		const std::string own = "\"processId\": " + std::to_string(currentProcessId());
		const size_t at = record.find(own);
		CHECK(at != std::string::npos);
		if (at != std::string::npos) record.replace(at, own.size(), "\"processId\": 2147483000");
		std::ofstream(kept / "session.json", std::ios::binary | std::ios::trunc) << record;
	}
	{
		/* a missing file fails the check here instead of throwing */
		std::error_code saved, snapshotSet, journalSet, detailsSet;
		const fs::file_time_type savedAt = fs::last_write_time(project, saved);
		fs::last_write_time(kept / "snapshot.chimeraProject", savedAt - std::chrono::hours(1), snapshotSet);
		fs::last_write_time(kept / "work.journal", savedAt - std::chrono::hours(1), journalSet);
		if (fs::exists(kept / "details.chimeraProject"))
			fs::last_write_time(kept / "details.chimeraProject", savedAt - std::chrono::minutes(59), detailsSet);
		CHECK(!saved && !snapshotSet && !journalSet && !detailsSet);
	}
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 30));
	CHECK(session.recoveredCopy.get().empty() && !fs::exists(kept));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* a folder with no snapshot is the remains of a clean end: it goes */
	fs::create_directories(kept);
	std::ofstream(kept / "session.json") << "{}";
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 30));
	CHECK(session.recoveredCopy.get().empty() && !fs::exists(kept));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* The copy kept against a crash, written every so many seconds
 * (crashCopySeconds; user-decided, 2026-12-07, issue 746): 60 by default, 0
 * keeps none. Only what changed since the last copy is written: frames put
 * on the movie's end go into the journal, and each copy is the rest of the
 * project without its movie and branches (details.chimeraProject); the whole
 * project (snapshot.chimeraProject) is written at the first copy and now and
 * then after. Recovered after a crash: after frames put on the end, after
 * writes cut short, and from a copy kept the way it was before. */
bool crashCopy(const char *package, const char *rom)
{
	const int before = failures;
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-crash-copy-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	auto opened = [](const fs::path &file, auto what) {
		const char *err = nullptr;
		ce_project *p = ce_project_open(file.string().c_str(), &err);
		const auto out = what(p);
		if (p != nullptr) ce_project_free(p);
		return out;
	};
	auto lines = [&](const fs::path &file) {
		return opened(file, [](ce_project *p) {
			uint64_t len = 0;
			const char *log = p != nullptr ? ce_project_log_text(p, &len) : nullptr;
			int64_t n = 0;
			for (uint64_t i = 0; log != nullptr && i < len; i++) n += log[i] == '|' && (i == 0 || log[i - 1] == '\n') ? 1 : 0;
			return p != nullptr ? n : int64_t{-1};
		});
	};
	auto branchCount = [&](const fs::path &file) {
		return opened(file, [](ce_project *p) { return p != nullptr ? ce_project_branch_count(p) : -1; });
	};
	auto markers = [&](const fs::path &file) {
		return opened(file, [](ce_project *p) {
			std::string all;
			for (int32_t i = 0; p != nullptr && i < ce_project_marker_count(p); i++)
				all += std::to_string(ce_project_marker_frame(p, i)) + ":" + ce_project_marker_text(p, i) + ";";
			return all;
		});
	};
	/* the Greenzone box's choice the copy holds, in TAStudio's part of the project */
	auto period = [&](const fs::path &file) {
		return opened(file, [](ce_project *p) {
			uint64_t len = 0;
			const char *t = p != nullptr ? ce_project_tastudio_text(p, &len) : nullptr;
			std::smatch m;
			const std::string text = t != nullptr ? std::string(t, static_cast<size_t>(len)) : std::string();
			return std::regex_search(text, m, std::regex("\"GreenzonePeriod\"\\s*:\\s*(\\d+)")) ? std::stoll(m[1].str()) : -1LL;
		});
	};
	auto title = [&](const fs::path &file) {
		return opened(file, [](ce_project *p) { return std::string(p != nullptr ? ce_project_title(p) : "?"); });
	};
	/* a whole copy as Chimera kept it before issue 746: the project, here
	 * under a title of its own to tell it from the project's file */
	auto keptBefore = [&](const fs::path &from, const fs::path &to) {
		const char *err = nullptr;
		ce_project *p = ce_project_open(from.string().c_str(), &err);
		if (p == nullptr) return;
		ce_project_set_title(p, "Kept before");
		ce_project_save(p, to.string().c_str(), &err);
		ce_project_free(p);
	};
	auto journaled = [](const fs::path &journal) {
		ce_movie_log *log = ce_movie_log_new();
		const int64_t n = ce_movie_log_journal_replay(log, journal.string().c_str()) >= 0 ? ce_movie_log_count(log) : -1;
		ce_movie_log_free(log);
		return n;
	};
	/* a recovery folder copied with the times its files were written, which
	 * say which copy is the newer; a write in flight (".new") left out */
	auto copyKeepingTimes = [](const fs::path &from, const fs::path &to) {
		std::error_code ec;
		fs::remove_all(to, ec);
		fs::create_directories(to, ec);
		for (const auto &f : fs::directory_iterator(from, ec))
		{
			if (!f.is_regular_file(ec) || f.path().extension() == ".new") continue;
			std::error_code copied;
			fs::copy_file(f.path(), to / f.path().filename(), fs::copy_options::overwrite_existing, copied);
			if (!copied) fs::last_write_time(to / f.path().filename(), fs::last_write_time(f.path(), ec), ec);
		}
	};
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		std::atomic<int> writes{0};
		session.beforeRecoveryWrite = [&] { writes++; };
		PianoRollViewModel roll(d, inputs, session);
		std::string error;
		/* 60 seconds by default; less than 0 is 0, none */
		CHECK(session.crashCopySeconds.get() == 60);
		session.crashCopySeconds.set(-3);
		CHECK(session.crashCopySeconds.get() == 0);
		session.backupFolder.set((dir / "backup").string());
		session.recoveryFolder.set((dir / "recovery").string());
		openGame(session, package, (dir / "walker.testrom").string(), error);
		CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 60));
		/* a movie of 20,000 frames of input drawn at random, and two branches as long */
		const size_t buttons = std::min<size_t>(session.buttonNames().size(), 8);
		uint64_t seed = 746;
		auto pressed = [&] {
			Buttons b;
			for (size_t i = 0; i < buttons; i++)
			{
				seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
				if ((seed >> 61) == 0) b.set(i);
			}
			return b;
		};
		auto grow = [&](int64_t frames) {
			const int64_t end = inputs.size();
			inputs.resize(end + frames);
			for (int64_t f = end; f < end + frames; f++) inputs.set(f, pressed());
			session.edited(end);
		};
		constexpr int64_t kLength = 20000;
		grow(kLength);
		std::vector<SessionViewModel::Branch> branches(2);
		for (size_t i = 0; i < branches.size(); i++)
		{
			branches[i].name = "Branch " + std::to_string(i + 1);
			branches[i].frame = 100;
			branches[i].text = inputs.text();
			branches[i].frames = kLength;
		}
		session.setBranches(branches);
		const fs::path project = dir / "walker.chimeraProject";
		CHECK(session.run("saveProject", {project.string()}, error).has_value());
		CHECK(d.until([&] { return session.projectPath.get() == project.string() && !session.unsaved.get(); }, 60));
		const fs::path kept = dir / "recovery" / session.projectId.get(), snapshot = kept / "snapshot.chimeraProject",
					   details = kept / "details.chimeraProject", journal = kept / "work.journal";
		/* 0: changes not saved, and nothing kept */
		session.markChanged();
		d.until([] { return false; }, 2.5);
		CHECK(session.unsaved.get() && !fs::exists(kept) && writes.load() == 0);
		/* every second: the whole project at once, beside its journal */
		session.crashCopySeconds.set(1);
		CHECK(d.until([&] { return session.keptCopyCostForTests().copies >= 1 && fs::exists(journal) && fs::exists(kept / "session.json"); }, 20));
		CHECK(lines(snapshot) == kLength && branchCount(snapshot) == 2 && !fs::exists(details));
		const fs::file_time_type wholeAt = fs::last_write_time(snapshot);
		const int64_t wholeBytes = static_cast<int64_t>(fs::file_size(snapshot));
		/* then the rest of the project alone, each time, while the movie grows:
		 * its new frames are the journal's, and the whole one is not written again */
		/* and a change to the rest of the project, which only the copies after it hold */
		CHECK(period(snapshot) == 1);
		session.greenzonePeriod.set(7);
		roll.run("addMarker", {int64_t{100}, std::string("late")}, error);
		const SessionViewModel::KeptCopyCost first = session.keptCopyCostForTests();
		for (int i = 0; i < 3; i++)
		{
			grow(600);
			const int64_t was = session.keptCopyCostForTests().copies;
			CHECK(d.until([&] { return session.keptCopyCostForTests().copies > was; }, 20));
		}
		const SessionViewModel::KeptCopyCost after = session.keptCopyCostForTests();
		const int64_t copies = after.copies - first.copies, perCopy = copies > 0 ? (after.bytes - first.bytes) / copies : -1;
		std::printf("crash copy: the whole copy %lld bytes; then %lld copies of the rest, %lld bytes each, while the movie grew\n",
			static_cast<long long>(wholeBytes), static_cast<long long>(copies), static_cast<long long>(perCopy));
		CHECK(copies >= 3 && perCopy > 0 && perCopy * 4 < wholeBytes);
		CHECK(fs::last_write_time(snapshot) == wholeAt && after.journalBytes == first.journalBytes);
		CHECK(fs::exists(details) && lines(details) == 0 && branchCount(details) == 0 && period(details) == 7 && period(snapshot) == 1);
		const int64_t total = kLength + 3 * 600;
		CHECK(d.until([&] { return journaled(journal) == total; }, 20));
		/* 60 seconds: one at once, then none for a while */
		const int was60 = writes.load();
		session.crashCopySeconds.set(60);
		d.until([] { return false; }, 0.5);
		const int at60 = writes.load();
		d.until([] { return false; }, 2.5);
		CHECK(at60 > was60 && writes.load() == at60);
		/* the folder as a crash leaves it: its writer a process that has ended */
		const fs::path aside = dir / "aside";
		CHECK(d.until([&] { return session.keptCopyCostForTests().copies > after.copies; }, 20));
		copyKeepingTimes(kept, aside);
		{
			std::string record = readFile(aside / "session.json");
			const std::string own = "\"processId\": " + std::to_string(currentProcessId());
			const size_t at = record.find(own);
			CHECK(at != std::string::npos);
			if (at != std::string::npos) record.replace(at, own.size(), "\"processId\": 2147483000");
			const auto t = fs::last_write_time(aside / "session.json");
			std::ofstream(aside / "session.json", std::ios::binary | std::ios::trunc) << record;
			fs::last_write_time(aside / "session.json", t);
		}
		CHECK(fs::exists(aside / "details.chimeraProject") && fs::last_write_time(aside / "details.chimeraProject") > fs::last_write_time(aside / "snapshot.chimeraProject"));
		/* 0 again: the copy this window kept goes */
		session.crashCopySeconds.set(0);
		CHECK(d.until([&] { return !fs::exists(kept); }, 10));
		d.until([] { return false; }, 1.5);
		CHECK(!fs::exists(kept));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		/* The folder put back, spoilt as `spoil` says, and the project opened:
		 * the copy the work was rebuilt into, the project then opened as saved */
		auto recovered = [&](const std::function<void()> &spoil) {
			copyKeepingTimes(aside, kept);
			spoil();
			session.run("openProject", {project.string(), std::string(package)}, error);
			fs::path copy;
			if (d.until([&] { return !session.recoveredCopy.get().empty(); }, 20)) copy = session.recoveredCopy.get();
			session.run("recoverWork", {false}, error);
			d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 30);
			session.run("close", {}, error);
			d.until([&] { return !session.isOpen.get(); }, 20);
			std::error_code ec;
			fs::remove_all(kept, ec);
			return copy;
		};
		auto says = [&](const char *what, const fs::path &copy) {
			std::printf("crash copy, %s: %lld frames, %d branches, markers [%s]\n", what, static_cast<long long>(lines(copy)),
				branchCount(copy), markers(copy).c_str());
		};
		/* as it was left: every frame the movie grew by, the branches, the marker */
		{
			const fs::path copy = recovered([] {});
			says("as left", copy);
			CHECK(lines(copy) == total && branchCount(copy) == 2 && markers(copy) == "100:late;" && period(copy) == 7);
		}
		/* writes cut short by the crash: the whole copy and the rest half
		 * written beside, the journal's last record torn, and a journal
		 * written again from the start half written beside: the last whole
		 * of each is read, and the torn record is not */
		{
			const fs::path copy = recovered([&] {
				auto half = [](const fs::path &from, const fs::path &to) {
					const std::string bytes = readFile(from);
					std::ofstream(to, std::ios::binary | std::ios::trunc) << bytes.substr(0, bytes.size() / 2);
				};
				half(kept / "snapshot.chimeraProject", kept / "snapshot.chimeraProject.new");
				half(kept / "details.chimeraProject", kept / "details.chimeraProject.new");
				half(kept / "work.journal", kept / "work.journal.new");
				const auto t = fs::last_write_time(kept / "work.journal");
				std::ofstream(kept / "work.journal", std::ios::binary | std::ios::app) << "A |..U";
				fs::last_write_time(kept / "work.journal", t);
			});
			says("writes cut short", copy);
			CHECK(lines(copy) == total && branchCount(copy) == 2 && markers(copy) == "100:late;" && period(copy) == 7);
		}
		/* a journal that does not read: the last whole copy, movie, branches and all */
		{
			const fs::path copy = recovered([&] {
				const auto t = fs::last_write_time(kept / "work.journal");
				std::ofstream(kept / "work.journal", std::ios::binary | std::ios::trunc) << "not a journal\n";
				fs::last_write_time(kept / "work.journal", t);
			});
			says("journal unreadable", copy);
			CHECK(lines(copy) == kLength && branchCount(copy) == 2 && period(copy) == 1);
		}
		/* A copy kept the way it was before: the whole project every time,
		 * and no rest. With its journal, the journal's work; without, its own */
		{
			const fs::path copy = recovered([&] {
				fs::remove(kept / "details.chimeraProject");
				keptBefore(project, kept / "snapshot.chimeraProject");
				fs::last_write_time(kept / "snapshot.chimeraProject", fs::file_time_type::clock::now());
			});
			says("kept before, with its journal", copy);
			CHECK(lines(copy) == total && branchCount(copy) == 2 && markers(copy) == "100:late;" && title(copy) == "Kept before");
		}
		{
			const fs::path copy = recovered([&] {
				fs::remove(kept / "details.chimeraProject");
				fs::remove(kept / "work.journal");
				keptBefore(project, kept / "snapshot.chimeraProject");
				fs::last_write_time(kept / "snapshot.chimeraProject", fs::file_time_type::clock::now());
			});
			says("kept before, no journal", copy);
			CHECK(lines(copy) == kLength && branchCount(copy) == 2 && title(copy) == "Kept before");
		}
	}
	removeTree(dir);
	return failures == before;
}

/* The copy kept against a crash is written on a thread of its own (issue
 * 696), and what could undo it or be undone by it waits for it. Each wait by
 * itself, with a write held open: the project closed (its folder is let go),
 * a machine started afresh (it has a new journal), and the work kept after
 * the core stopped (the program closes next, so it is all there on return).
 * The save's wait is in crashRecovery. */
bool recoveryWaits(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	auto lines = [](const fs::path &file) {
		const char *err = nullptr;
		ce_project *p = ce_project_open(file.string().c_str(), &err);
		uint64_t len = 0;
		const char *log = p != nullptr ? ce_project_log_text(p, &len) : nullptr;
		int64_t n = 0;
		for (uint64_t i = 0; log != nullptr && i < len; i++) n += log[i] == '|' && (i == 0 || log[i - 1] == '\n') ? 1 : 0;
		if (p != nullptr) ce_project_free(p);
		return n;
	};
	for (const std::string what : {"close", "journal", "keepWork"})
	{
#ifdef _WIN32
		if (what == "journal") continue;   /* it tells the journals apart by their inode */
#endif
		const fs::path dir = fs::temp_directory_path() /
			("chimera-test-waits-" + what + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
		fs::create_directories(dir);
		fs::copy_file(rom, dir / "walker.testrom");
		{
			ManualDispatcher d;
			InputLog inputs;
			/* held open while `hold` is set, 60 s at the most; with `slow`, each takes a while more */
			std::atomic<bool> hold{false}, held{false}, slow{false};
			SessionViewModel session(d, inputs);
			session.beforeRecoveryWrite = [&] {
				for (int i = 0; hold && i < 6000; i++)
				{
					held = true;
					std::this_thread::sleep_for(std::chrono::milliseconds(10));
				}
				held = false;
				if (slow) std::this_thread::sleep_for(std::chrono::milliseconds(700));
			};
			std::string error;
			session.recoveryFolder.set((dir / "recovery").string());
			openGame(session, package, (dir / "walker.testrom").string(), error);
			CHECK(d.until([&] { return session.isOpen.get(); }, 60));
			session.recordingMode.set(true);
			const fs::path project = dir / "walker.chimeraProject";
			CHECK(session.run("saveProject", {project.string()}, error).has_value());
			CHECK(d.until([&] { return session.projectPath.get() == project.string() && !session.unsaved.get(); }, 20));
			const fs::path kept = dir / "recovery" / session.projectId.get(), snapshot = kept / "snapshot.chimeraProject";
			auto advance = [&](int64_t to) {
				while (session.frame.get() < to)
				{
					const int64_t was = session.frame.get();
					session.run("frameAdvance", {}, error);
					if (!d.until([&] { return session.frame.get() > was; }, 20)) return false;
				}
				return true;
			};
			hold = true;
			CHECK(advance(1) && d.until([&] { return held.load(); }, 10));
			CHECK(advance(10) && held);
			if (what == "close")
			{
				session.run("close", {}, error);
				d.until([&] { return !session.isOpen.get() || !fs::exists(kept); }, 2);
				CHECK(held && session.isOpen.get() && fs::exists(kept / "work.journal"));
				hold = false;
				CHECK(d.until([&] { return !session.isOpen.get() && !fs::exists(kept); }, 20));
				d.until([] { return false; }, 0.5);
				CHECK(!held && !fs::exists(kept));
			}
#ifndef _WIN32
			else if (what == "journal")
			{
				auto journal = [&] {
					struct stat st {};
					return ::stat((kept / "work.journal").c_str(), &st) == 0 ? static_cast<uint64_t>(st.st_ino) : uint64_t{0};
				};
				const uint64_t was = journal();
				CHECK(was != 0);
				/* the machine started afresh has no journal, and needs one at its
				 * first change: a frame past the movie's end. A journal is not
				 * started within a second of the one before, so that second goes
				 * by first; or the machine sleeps past the write held here */
				d.until([] { return false; }, 1.5);
				session.run("restart", {}, error);
				CHECK(d.until([&] { return session.isOpen.get() && session.frame.get() == 0; }, 20));
				/* not waited for: the machine waits for the write held as soon as
				 * a journal is due, at that change or at once (the change before
				 * the restart is let go of a moment after it) */
				for (int i = 0; i < 11; i++) session.run("frameAdvance", {}, error);
				d.until([&] { return journal() != was; }, 3);
				CHECK(held && journal() == was);
				hold = false;
				CHECK(d.until([&] { return session.frame.get() == 11 && session.unsaved.get(); }, 20));
				CHECK(d.until([&] { return journal() != was && journal() != 0; }, 20));
				CHECK(d.until([&] { return fs::exists(snapshot) && fs::exists(kept / "session.json"); }, 10));
			}
#endif
			else if (what == "keepWork")
			{
				slow = true;
				std::thread release([&hold] {
					std::this_thread::sleep_for(std::chrono::milliseconds(300));
					hold = false;
				});
				CHECK(session.run("stoppedChoice", {std::string("keepWork")}, error).has_value());
				/* at once, with nothing waited for: the frames played after the write held began */
				const int64_t there = lines(snapshot);
				release.join();
				if (there != 10) std::fprintf(stderr, "keepWork: %lld frames kept on return\n", static_cast<long long>(there));
				CHECK(there == 10 && fs::exists(kept / "session.json"));
				slow = false;
			}
			hold = false;
			if (session.isOpen.get())
			{
				session.run("close", {}, error);
				CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
			}
		}
		std::error_code ec;
		fs::remove_all(dir, ec);
	}
	return true;
}

/* The same project started again - System > Reboot Core, a script's reboot,
 * a setting that restarts the core - keeps its changes not saved marked so,
 * and what goes by the mark: the autosave and the copy kept against a
 * crash. A saved project stays saved, and another project starts unmarked */
bool rebootKeepsUnsaved(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-reboot-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "other");
	fs::copy_file(rom, dir / "walker.testrom");
	fs::copy_file(rom, dir / "other" / "other.testrom");
	auto lines = [](const fs::path &file) {
		const char *err = nullptr;
		ce_project *p = ce_project_open(file.string().c_str(), &err);
		uint64_t len = 0;
		const char *log = p != nullptr ? ce_project_log_text(p, &len) : nullptr;
		int64_t n = 0;
		for (uint64_t i = 0; log != nullptr && i < len; i++) n += log[i] == '|' && (i == 0 || log[i - 1] == '\n') ? 1 : 0;
		if (p != nullptr) ce_project_free(p);
		return n;
	};
	/* what a crash now would give back: the movie the journal ends on */
	auto journaled = [](const fs::path &kept, const fs::path &aside) {
		fs::remove_all(aside);
		copyAsCrashed(kept, aside);
		ce_movie_log *log = ce_movie_log_new();
		const int64_t n = ce_movie_log_journal_replay(log, (aside / "work.journal").string().c_str()) >= 0 ? ce_movie_log_count(log) : -1;
		ce_movie_log_free(log);
		return n;
	};
	{
		ManualDispatcher d;
		InputLog inputs;
		/* a write of the copy kept, held open while `hold` is set, 60 s at the most */
		std::atomic<bool> hold{false}, held{false};
		SessionViewModel session(d, inputs);
		session.beforeRecoveryWrite = [&] {
			for (int i = 0; hold && i < 6000; i++)
			{
				held = true;
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			held = false;
		};
		session.turboSeek.set(true);
		PianoRollViewModel roll(d, inputs, session);
		std::string error;
		session.recoveryFolder.set((dir / "recovery").string());
		/* the copy kept against a crash every second, not the minute it is by default */
		session.crashCopySeconds.set(1);
		openGame(session, package, (dir / "walker.testrom").string(), error);
		CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 60));
		auto record = [&](int64_t to) {
			session.run("seek", {roll.frameCount.get()}, error);
			if (!d.until([&] { return session.frame.get() == roll.frameCount.get(); }, 20)) return false;
			session.recordingMode.set(true);
			while (session.frame.get() < to)
			{
				const int64_t was = session.frame.get();
				session.run("frameAdvance", {}, error);
				if (!d.until([&] { return session.frame.get() > was; }, 20)) return false;
			}
			return d.until([&] { return session.unsaved.get() && roll.frameCount.get() == to; }, 20);
		};
		auto again = [&](const std::function<void()> &how) {
			const int64_t was = session.opens.get();
			how();
			const bool opened = d.until([&] { return session.opens.get() > was && session.isOpen.get(); }, 60);
			d.until([] { return false; }, 0.2);
			return opened && !session.recordingMode.get();
		};
		auto reboot = [&] { session.run("restart", {}, error); };
		const fs::path project = dir / "walker.chimeraProject";
		auto save = [&] {
			session.run("saveProject", {project.string()}, error);
			return d.until([&] { return session.projectPath.get() == project.string() && !session.unsaved.get(); }, 20);
		};
		CHECK(record(5) && save());
		/* saved: still saved after each */
		CHECK(again(reboot) && !session.unsaved.get());
		CHECK(again([&] { session.run("rebootForScript", {}, error); }) && !session.unsaved.get());
		CHECK(again([&] { session.changeSettings("{\"initFillByte\": 171}", [](bool, std::string) {}); }) && !session.unsaved.get());
		/* not saved: still not saved after each, its frames still there */
		CHECK(record(10));
		CHECK(again(reboot) && session.unsaved.get() && roll.frameCount.get() == 10);
		CHECK(again([&] { session.run("rebootForScript", {}, error); }) && session.unsaved.get());
		CHECK(again([&] { session.changeSettings("{\"initFillByte\": 3}", [](bool, std::string) {}); }) && session.unsaved.get());
		CHECK(roll.frameCount.get() == 10 && lines(project) == 5);
		/* the autosave writes them */
		CHECK(record(12) && again(reboot));
		session.autosaveSeconds.set(1);
		CHECK(d.until([&] { return !session.unsaved.get() && lines(project) == 12; }, 20));
		session.autosaveSeconds.set(0);
		/* A change made after the machine is up and before the window has
		 * heard: kept marked. A save asked for then covers what came before
		 * it, so it clears the mark; a change after that save does not let it */
		auto beforeHeard = [&](const std::function<void()> &what) {
			return again([&] {
				reboot();
				session.onMachineWait([](ce_session *) {});
				what();
			});
		};
		CHECK(beforeHeard([&] { roll.run("addMarker", {int64_t{3}, std::string("during")}, error); }) && session.unsaved.get());
		CHECK(roll.markerCount.get() == 1);
		CHECK(beforeHeard([&] { session.run("saveProject", {}, error); }) && d.until([&] { return !session.unsaved.get(); }, 5));
		CHECK(beforeHeard([&] {
			session.run("saveProject", {}, error);
			roll.run("addMarker", {int64_t{4}, std::string("after")}, error);
		}) && session.unsaved.get());
		CHECK(save());
		/* The copy kept against a crash: there after a reboot, and what is
		 * recorded from then on goes in it. A write from before the reboot,
		 * ending after it, is followed by newer ones and replaces none */
		const fs::path kept = dir / "recovery" / session.projectId.get();
		hold = true;
		CHECK(record(15) && d.until([&] { return held.load(); }, 10));
		reboot();
		CHECK(d.until([&] { return session.frame.get() == 0; }, 60) && session.unsaved.get());
		CHECK(held && fs::exists(kept / "work.journal") && journaled(kept, dir / "aside") == 15);
		hold = false;
		CHECK(record(20) && again(reboot) && session.unsaved.get());
		/* the machine started again has a new journal, and the copy after it is whole */
		CHECK(d.until([&] { return lines(kept / "snapshot.chimeraProject") == 20; }, 20));
		d.until([] { return false; }, 3);
		CHECK(lines(kept / "snapshot.chimeraProject") == 20 && journaled(kept, dir / "aside") == 20);
		/* another project: its own, with nothing changed, and the copy of the one left is let go */
		CHECK(again([&] { openGame(session, package, (dir / "other" / "other.testrom").string(), error); }));
		CHECK(session.projectTitle.get() == "other" && !session.unsaved.get() && !fs::exists(kept));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	removeTree(dir);
	return true;
}

/* New settings with which the machine does not start - Project Settings'
 * Restart with these, or a core's settings applied - start it again with the
 * ones it had (user-decided, 2026-12-02), and say so. Before, the project was
 * closed, while Project Settings said it kept the settings it had; and a wait
 * for a file the new settings need was said, at once, not to have started.
 * The core here refuses (startTrouble 1), stops (2) or never comes back (3,
 * alone with a start limit of seconds: settingsThatHang); 4 needs a file. */
bool settingsFallBack(const char *rom, const char *troublePackage, bool hang)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(troublePackage, ec) == 0 || ec)
	{
		std::printf("SKIP settings fall back: the package that starts badly was not made\n");
		return false;
	}
	if (hang && std::getenv("CHIMERA_START_TIMEOUT_MS") == nullptr)
	{
		std::printf("SKIP settings that hang: CHIMERA_START_TIMEOUT_MS is not set, and the start would be given up after two minutes\n");
		return false;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-settings-back-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	for (const char *sub : {"Cores", "Firmware", "away"}) fs::create_directories(dir / sub);
	const fs::path core = dir / "Cores" / "synth-trouble.chimeraCore";
	fs::copy_file(troublePackage, core);
	const fs::path logo = dir / "away" / "logo.bin";
	std::ofstream(logo, std::ios::binary) << "the original logo";
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	SettingsViewModel settings(d, session);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (dir / "Cores").string(), error);
	installed.set("firmwareFolder", (dir / "Firmware").string(), error);
	session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
		[&installed] { return installed.firmwareFolders(); });
	session.recoveryFolder.set((dir / "recovery").string());
	RowModel *files = nullptr;
	for (const auto &r : session.rowLists())
		if (r.name == "projectFiles") files = r.model;
	CHECK(files != nullptr);
	if (files == nullptr) return false;
	const fs::path project = gameProject(core.string(), rom, dir / "p" / "p.chimeraProject", "p");
	auto trouble = [&] {
		std::string t;
		session.onMachineWait([&](ce_session *) { t = session.settingsOnMachine(); });
		json::Json j;
		std::string err;
		const json::Json *v = json::parse(t, j, err) ? j.find("startTrouble") : nullptr;
		return v != nullptr ? static_cast<int64_t>(v->number()) : int64_t{0};
	};
	/* the project open, ten frames saved and five more not */
	/* recorded up to a frame, a frame at a time */
	auto recordTo = [&](int64_t to) {
		session.recordingMode.set(true);
		while (session.frame.get() < to)
		{
			const int64_t was = session.frame.get();
			session.run("frameAdvance", {}, error);
			if (!d.until([&] { return session.frame.get() > was; }, 20)) return false;
		}
		return d.until([&] { return roll.frameCount.get() == to; }, 20);
	};
	auto fresh = [&] {
		const int64_t was = session.opens.get();
		session.run("openProject", {project.string()}, error);
		const char *step = "open";
		bool ok = d.until([&] { return session.opens.get() > was && session.isOpen.get() && session.hasProject.get(); }, 60);
		if (ok) step = "ten frames", ok = recordTo(10);
		if (ok)
		{
			step = "the save";
			session.run("saveProject", {}, error);
			ok = d.until([&] { return !session.unsaved.get(); }, 20);
		}
		if (ok) step = "five more", ok = recordTo(15) && d.until([&] { return session.unsaved.get(); }, 20);
		if (ok) step = "the settings' rows", ok = d.until([&] { return settings.rowLists()[0].model->rowCount() > 0; }, 20);
		if (!ok)
			std::fprintf(stderr, "  the project not made ready at %s: frame %lld, frames %lld, unsaved %d, recording %d\n", step,
				(long long)session.frame.get(), (long long)roll.frameCount.get(), session.unsaved.get(), session.recordingMode.get());
		return ok;
	};
	/* the setting given, and the restart asked for the way named */
	auto tryIt = [&](int64_t value, bool project) {
		settings.status.set("");
		if (!settings.run("set", {std::string("startTrouble"), value}, error)) return false;
		return project ? settings.run("restartWith", {}, error).has_value() : settings.run("apply", {}, error).has_value();
	};
	const std::string putBack = "The machine did not start with the new settings, so the project keeps the settings it had.";
	auto keptOld = [&](int64_t failedBefore, const char *what) {
		const bool said = d.until([&] { return settings.status.get() == putBack; }, 300);
		/* still said once the machine's opening has been heard */
		d.until([] { return false; }, 1);
		const bool ok = said && settings.status.get() == putBack && session.isOpen.get() && session.hasProject.get() && session.unsaved.get() && roll.frameCount.get() == 15 &&
			trouble() == 0 && session.openFailures.get() == failedBefore &&
			session.status.get().rfind("The machine did not start with the new settings (", 0) == 0 &&
			session.status.get().find("so it started again with the settings it had") != std::string::npos;
		if (!ok)
			std::fprintf(stderr, "  %s: said \"%s\", open %d, unsaved %d, frames %lld, startTrouble %lld, boxes %lld, status \"%s\"\n", what,
				settings.status.get().c_str(), session.isOpen.get(), session.unsaved.get(), (long long)roll.frameCount.get(), (long long)trouble(),
				(long long)(session.openFailures.get() - failedBefore), session.status.get().c_str());
		return ok;
	};
	if (hang)
	{
		/* never comes back: the start given up, and the settings it had */
		for (bool viaProject : {true, false})
		{
			CHECK(fresh());
			const int64_t failed = session.openFailures.get();
			CHECK(tryIt(3, viaProject));
			CHECK(keptOld(failed, viaProject ? "hang, Project Settings" : "hang, applied"));
			session.run("close", {}, error);
			CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		}
		removeTree(dir);
		return true;
	}
	/* refused, and stopped: started again with the settings it had, the
	 * changes not saved still there and still so marked, and no box */
	for (int64_t value : {int64_t{1}, int64_t{2}})
		for (bool viaProject : {true, false})
		{
			CHECK(fresh());
			const int64_t failed = session.openFailures.get();
			CHECK(tryIt(value, viaProject));
			CHECK(keptOld(failed, value == 1 ? (viaProject ? "refused, Project Settings" : "refused, applied") : (viaProject ? "stopped, Project Settings" : "stopped, applied")));
			session.run("close", {}, error);
			CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		}
	/* a file the new settings need, not found: the wait is not said to have
	 * failed. Located, the machine starts with them; cancelled, with the ones it had */
	for (bool locate : {true, false})
	{
		CHECK(fresh());
		const int64_t failed = session.openFailures.get();
		CHECK(tryIt(4, true));
		CHECK(d.until([&] { return session.resolvingFiles.get() && files->rowCount() == 2; }, 60));
		d.until([] { return false; }, 0.5);
		CHECK(settings.status.get() == "Restarting...");
		if (locate)
		{
			CHECK(session.run("locateProjectFile", {int64_t{1}, logo.string()}, error).has_value());
			CHECK(d.until([&] {
				std::string state;
				if (files->rowCount() == 2) fromValue(files->cell(1, 3), state);
				return state == "found, hash matches";
			}, 20));
			CHECK(session.run("openWithFiles", {}, error).has_value());
			CHECK(d.until([&] { return settings.status.get() == "The machine started again with the new settings, at frame 0"; }, 60));
			d.until([] { return false; }, 1);
			CHECK(settings.status.get() == "The machine started again with the new settings, at frame 0");
			CHECK(session.isOpen.get() && session.unsaved.get() && roll.frameCount.get() == 15 && trouble() == 4);
		}
		else
		{
			CHECK(session.run("cancelOpen", {}, error).has_value());
			CHECK(keptOld(failed, "the file not located"));
			CHECK(session.status.get().find("The firmware this project needs was not found") != std::string::npos);
		}
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	/* the settings it had do not start either (its core gone meanwhile): the
	 * project closes, as a restart that fails, and both are said */
	{
		CHECK(fresh());
		const int64_t failed = session.openFailures.get();
		settings.status.set("");
		CHECK(settings.run("set", {std::string("startTrouble"), int64_t{1}}, error));
		fs::rename(core, dir / "away" / "synth-trouble.chimeraCore");
		CHECK(settings.run("restartWith", {}, error).has_value());
		CHECK(d.until([&] { return session.openFailures.get() > failed; }, 60));
		d.until([] { return false; }, 0.5);
		CHECK(!session.isOpen.get() && !session.hasProject.get());
		CHECK(settings.status.get().rfind("The machine did not start with the new settings (", 0) == 0 &&
			settings.status.get().find("nor again with the settings it had (") != std::string::npos && settings.status.get() == session.status.get());
		fs::rename(dir / "away" / "synth-trouble.chimeraCore", core);
	}
	removeTree(dir);
	return true;
}

/* A restart with changes not saved (user-decided, 2026-12-02): the window
 * asks Save, Don't Save or Cancel first (window tests), and a script's
 * restart is not asked about. Either way a restart that fails leaves the
 * changes to be recovered, even ones made the moment before it, too new
 * for the copy kept every five seconds: a script that edits and reboots at
 * once lost them, with nothing kept. And a save that fails is counted, so
 * that the window lets go of the restart (or close) that waited for it. */
bool restartKeepsWork(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-restart-work-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "away");
	fs::copy_file(package, dir / "synth.chimeraCore");
	fs::copy_file(rom, dir / "walker.testrom");
	const fs::path core = dir / "synth.chimeraCore", project = dir / "walker.chimeraProject";
	/* what a crash now would give back: the movie the journal ends on */
	auto journaled = [&](const fs::path &kept) {
		const fs::path aside = dir / "aside";
		fs::remove_all(aside);
		copyAsCrashed(kept, aside);
		ce_movie_log *log = ce_movie_log_new();
		const int64_t n = ce_movie_log_journal_replay(log, (aside / "work.journal").string().c_str()) >= 0 ? ce_movie_log_count(log) : -1;
		ce_movie_log_free(log);
		return n;
	};
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	session.recoveryFolder.set((dir / "recovery").string());
	auto saveFailuresNow = [&] {
		const std::optional<Value> v = session.get("saveFailures");
		return v.has_value() && std::holds_alternative<int64_t>(*v) ? std::get<int64_t>(*v) : int64_t{-1};
	};
	for (const char *how : {"restart", "rebootForScript"})
	{
		const int64_t was = session.opens.get();
		openGame(session, core.string(), rom, error, project);
		CHECK(d.until([&] { return session.opens.get() > was && session.isOpen.get() && session.hasProject.get(); }, 60));
		session.recordingMode.set(true);
		for (int i = 0; i < 10; i++) session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return roll.frameCount.get() == 10; }, 20));
		session.run("saveProject", {}, error);
		CHECK(d.until([&] { return !session.unsaved.get(); }, 20));
		const fs::path kept = dir / "recovery" / session.projectId.get();
		d.until([] { return false; }, 0.3);
		CHECK(!fs::exists(kept));
		/* five frames put in, and the restart asked for at once; its core is gone, so it fails */
		fs::rename(core, dir / "away" / "synth.chimeraCore");
		const int64_t failed = session.openFailures.get();
		CHECK(roll.run("insertFrames", {int64_t{10}, int64_t{5}}, error).has_value() && session.unsaved.get());
		session.run(how, {}, error);
		CHECK(d.until([&] { return session.openFailures.get() > failed && !session.isOpen.get(); }, 60));
		fs::rename(dir / "away" / "synth.chimeraCore", core);
		/* the fifteen frames are kept against a crash, the five new ones with them */
		CHECK(journaled(kept) == 15);
		fs::remove_all(kept);
	}
	/* a save that fails: counted, the changes still not saved */
	{
		const int64_t was = session.opens.get();
		openGame(session, core.string(), rom, error, project);
		CHECK(d.until([&] { return session.opens.get() > was && session.isOpen.get() && session.hasProject.get(); }, 60));
		session.recordingMode.set(true);
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.unsaved.get(); }, 20));
		const int64_t before = saveFailuresNow();
		CHECK(before >= 0);
		/* a folder where the file would go */
		fs::create_directories(dir / "taken.chimeraProject");
		session.run("saveProject", {(dir / "taken.chimeraProject").string()}, error);
		CHECK(d.until([&] { return saveFailuresNow() == before + 1; }, 20));
		CHECK(session.unsaved.get() && session.status.get().rfind("Could not save", 0) == 0);
		session.run("saveProject", {}, error);
		CHECK(d.until([&] { return !session.unsaved.get(); }, 20) && saveFailuresNow() == before + 1);
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	removeTree(dir);
	return true;
}

/* A project waiting to open - for a file it needs, or for the answer about
 * a crash's work - while another project is opened instead, as a script,
 * the MCP server or a file handed over by a second start of Chimera can
 * (user-decided, 2026-12-02): the other project's open ends the wait and
 * closes Locate Project Files or the question, and the project that waited
 * never starts over the one now open. Before, its Open went on over it and
 * the program stopped (miniBox: "failed to map block"). What was kept
 * against a crash for the project that waited stays. */
bool anotherOpenEndsWait(const char *package, const char *rom, const char *hashedPackage)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(hashedPackage, ec) == 0 || ec)
	{
		std::printf("SKIP another open ends a wait: the package with a hashed firmware was not made\n");
		return false;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-wait-other-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	for (const char *sub : {"Cores", "Firmware", "a", "b", "away"}) fs::create_directories(dir / sub);
	fs::copy_file(hashedPackage, dir / "Cores" / "synth-hashed.chimeraCore");
	fs::copy_file(package, dir / "Cores" / "synth-box.chimeraCore");
	fs::copy_file(rom, dir / "a" / "a.testrom");
	fs::copy_file(rom, dir / "b" / "b.testrom");
	const fs::path logo = dir / "Firmware" / "logo.bin", away = dir / "away" / "logo.bin";
	std::ofstream(logo, std::ios::binary) << "the original logo";
	const fs::path A = gameProject((dir / "Cores" / "synth-hashed.chimeraCore").string(), (dir / "a" / "a.testrom").string(), dir / "a" / "a.chimeraProject", "a");
	const fs::path B = gameProject((dir / "Cores" / "synth-box.chimeraCore").string(), (dir / "b" / "b.testrom").string(), dir / "b" / "b.chimeraProject", "b");
	auto lines = [](const fs::path &file) {
		const char *err = nullptr;
		ce_project *p = ce_project_open(file.string().c_str(), &err);
		uint64_t len = 0;
		const char *log = p != nullptr ? ce_project_log_text(p, &len) : nullptr;
		int64_t n = 0;
		for (uint64_t i = 0; log != nullptr && i < len; i++) n += log[i] == '|' && (i == 0 || log[i - 1] == '\n') ? 1 : 0;
		if (p != nullptr) ce_project_free(p);
		return n;
	};
	/* what a crash now would give back: the movie the journal ends on */
	auto journaled = [&](const fs::path &kept) {
		const fs::path aside = dir / "aside";
		fs::remove_all(aside);
		copyAsCrashed(kept, aside);
		ce_movie_log *log = ce_movie_log_new();
		const int64_t n = ce_movie_log_journal_replay(log, (aside / "work.journal").string().c_str()) >= 0 ? ce_movie_log_count(log) : -1;
		ce_movie_log_free(log);
		return n;
	};
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (dir / "Cores").string(), error);
	installed.set("firmwareFolder", (dir / "Firmware").string(), error);
	session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
		[&installed] { return installed.firmwareFolders(); });
	session.recoveryFolder.set((dir / "recovery").string());
	session.backupFolder.set((dir / "backup").string());
	session.cacheFolder.set((dir / "cache").string());
	RowModel *files = nullptr;
	for (const auto &r : session.rowLists())
		if (r.name == "projectFiles") files = r.model;
	CHECK(files != nullptr);
	if (files == nullptr) return false;
	auto open = [&](const fs::path &project, const char *title) {
		const int64_t was = session.opens.get();
		session.run("openProject", {project.string()}, error);
		const bool opened = d.until([&] { return session.opens.get() > was && session.isOpen.get() && session.projectTitle.get() == title; }, 60);
		d.until([] { return false; }, 0.2);
		return opened;
	};
	auto record = [&](int64_t to) {
		session.run("seek", {roll.frameCount.get()}, error);
		if (!d.until([&] { return session.frame.get() == roll.frameCount.get(); }, 20)) return false;
		session.recordingMode.set(true);
		while (session.frame.get() < to)
		{
			const int64_t was = session.frame.get();
			session.run("frameAdvance", {}, error);
			if (!d.until([&] { return session.frame.get() > was; }, 20)) return false;
		}
		return d.until([&] { return session.unsaved.get() && roll.frameCount.get() == to; }, 20);
	};
	/* moved, a failure said rather than thrown */
	auto move = [&](const fs::path &from, const fs::path &to) {
		fs::rename(from, to, ec);
		CHECK(!ec);
	};
	/* A, made afresh: five frames saved, ten in all, the ten kept against a
	 * crash; then started again with its firmware gone, so that it waits */
	auto waitingA = [&] {
		gameProject((dir / "Cores" / "synth-hashed.chimeraCore").string(), (dir / "a" / "a.testrom").string(), A, "a");
		if (!open(A, "a") || !record(5)) return fs::path();
		session.run("saveProject", {}, error);
		if (!d.until([&] { return !session.unsaved.get(); }, 20) || !record(10)) return fs::path();
		const fs::path kept = dir / "recovery" / session.projectId.get();
		if (!d.until([&] { return journaled(kept) == 10; }, 20)) return fs::path();
		move(logo, away);
		session.run("restart", {}, error);
		const bool waits = d.until([&] { return session.resolvingFiles.get() && files->rowCount() == 2; }, 60);
		return waits && !session.isOpen.get() ? kept : fs::path();
	};

	/* another project opened while A waits for its firmware: the wait ends
	 * and Locate Project Files closes; B is open; A's work is still kept */
	fs::path kept = waitingA();
	CHECK(!kept.empty());
	CHECK(open(B, "b"));
	CHECK(d.until([&] { return !session.resolvingFiles.get() && files->rowCount() == 0; }, 20));
	CHECK(!session.run("openWithFiles", {}, error).has_value());
	CHECK(journaled(kept) == 10);
	CHECK(lines(A) == 5);
	move(away, logo);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));

	/* the same with A's firmware located first, then B opened with work of
	 * its own, then Open pressed in the Locate window had it stayed: A does
	 * not start over B, and B's work is untouched */
	kept = waitingA();
	CHECK(!kept.empty());
	move(away, logo);
	CHECK(session.run("locateProjectFile", {int64_t{1}, logo.string()}, error).has_value());
	CHECK(d.until([&] {
		std::string state;
		if (files->rowCount() == 2) fromValue(files->cell(1, 3), state);
		return state == "found, hash matches";
	}, 20));
	CHECK(open(B, "b") && record(3));
	CHECK(d.until([&] { return !session.resolvingFiles.get(); }, 20));
	CHECK(!session.run("openWithFiles", {}, error).has_value());
	d.until([] { return false; }, 1);
	CHECK(session.isOpen.get() && session.projectTitle.get() == "b" && roll.frameCount.get() == 3 && session.unsaved.get());
	CHECK(journaled(kept) == 10);
	session.run("saveProject", {}, error);
	CHECK(d.until([&] { return !session.unsaved.get(); }, 20) && lines(B) == 3);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));

	/* A's work left as a crash would leave it (its writer a process that has
	 * ended), A opened again: the question about it is asked, and B opened
	 * meanwhile closes it; A does not start over B, and the copy of A's work
	 * made among the backups stays */
	{
		std::string writer = readFile(kept / "session.json");
		const std::string own = "\"processId\": " + std::to_string(currentProcessId());
		const size_t at = writer.find(own);
		CHECK(at != std::string::npos);
		if (at != std::string::npos) writer.replace(at, own.size(), "\"processId\": 2147483000");
		std::ofstream(kept / "session.json", std::ios::binary | std::ios::trunc) << writer;
	}
	session.run("openProject", {A.string()}, error);
	CHECK(d.until([&] { return !session.recoveredCopy.get().empty(); }, 30));
	const fs::path copy = session.recoveredCopy.get();
	CHECK(!session.isOpen.get() && lines(copy) == 10);
	CHECK(open(B, "b"));
	CHECK(d.until([&] { return session.recoveredCopy.get().empty(); }, 20));
	CHECK(!session.run("recoverWork", {true}, error).has_value());
	d.until([] { return false; }, 1);
	CHECK(session.isOpen.get() && session.projectTitle.get() == "b" && roll.frameCount.get() == 3);
	CHECK(fs::exists(copy) && lines(copy) == 10);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* A branch made while playing ahead, the project saved, closed and opened
 * again, the branch loaded (issue 661). The reporter saw 4335/4334 in the
 * frame counter and took the movie to be a frame short. It was not: the
 * movie and the branch both held 4335 frames. The counter's second figure
 * is the last frame with input counted from zero (issue 433), so a movie
 * played to its end reads one past it; kept as it is (owner, 2026-11-27). */
/* A new branch's name takes the number after the highest any branch of the
 * project has had (user-decided, 2026-12-07, issue 733): the name was the
 * branch's place in the list, so after a removal two branches had the same
 * name. Never a number taken before, a removed branch's included, and after
 * the project is saved and opened again; a branch given a name takes a
 * number too, as the list counts it; a name written by hand as the default
 * name is written counts as well. */
bool branchNumbers(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const int before = failures;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-branch-numbers-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	std::string error;
	session.cacheFolder.set((dir / "cache").string());
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	const fs::path project = dir / "walker.chimeraProject";
	CHECK(session.run("saveProject", {project.string()}, error).has_value());
	CHECK(d.until([&] { return session.projectPath.get() == project.string() && session.hasProject.get(); }, 20));
	auto names = [&] {
		std::string all;
		for (int64_t i = 0; i < branches.count.get(); i++)
		{
			std::string n;
			fromValue(branches.rowLists()[0].model->cell(i, 0), n);
			all += (all.empty() ? "" : ", ") + n;
		}
		return all;
	};
	auto make = [&](const std::string &name) {
		const int64_t made = branches.made.get();
		CHECK(branches.run("create", {name}, error).has_value());
		CHECK(d.until([&] { return branches.made.get() == made + 1; }, 20));
	};
	CHECK(branches.nextNumber.get() == 1);
	for (int i = 0; i < 3; i++) make("");
	CHECK_TEXT(names(), "Branch 1, Branch 2, Branch 3");
	/* the highest removed: its number is not given again */
	CHECK(branches.run("remove", {int64_t{2}}, error).has_value());
	CHECK(branches.nextNumber.get() == 4);
	make("");
	CHECK_TEXT(names(), "Branch 1, Branch 2, Branch 4");
	/* one in the middle removed, then two made: the numbers go on */
	CHECK(branches.run("remove", {int64_t{1}}, error).has_value());
	make("");
	make("");
	CHECK_TEXT(names(), "Branch 1, Branch 4, Branch 5, Branch 6");
	/* a branch given a name takes the next number as well */
	make("Boss");
	make("");
	CHECK_TEXT(names(), "Branch 1, Branch 4, Branch 5, Branch 6, Boss, Branch 8");
	/* a name written as the default one is, by hand: counted */
	CHECK(branches.run("rename", {int64_t{0}, std::string("Branch 20")}, error).has_value());
	CHECK(branches.nextNumber.get() == 21);
	CHECK(branches.run("rename", {int64_t{0}, std::string("Branch 1")}, error).has_value());
	CHECK(branches.nextNumber.get() == 9);
	/* the highest ones removed, the project saved and opened again: still not given again */
	CHECK(branches.run("removeRows", {std::string("3,4,5")}, error).has_value());
	CHECK_TEXT(names(), "Branch 1, Branch 4, Branch 5");
	CHECK(branches.nextNumber.get() == 9);
	session.run("saveProject", {}, error);
	CHECK(d.until([&] { return !session.unsaved.get(); }, 20));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	const int64_t opens = session.opens.get();
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session.opens.get() > opens && session.projectPath.get() == project.string() && branches.count.get() == 3; }, 60));
	std::printf("branch numbers: opened again with %s, the next number %lld\n", names().c_str(), static_cast<long long>(branches.nextNumber.get()));
	CHECK(branches.nextNumber.get() == 9);
	make("");
	CHECK_TEXT(names(), "Branch 1, Branch 4, Branch 5, Branch 9");
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return failures == before;
}

bool branchAfterReopen(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-reopen-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	std::string error;
	session.cacheFolder.set((dir / "cache").string());
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	session.recordingMode.set(true);
	session.showFrameCounter.set(true);
	const fs::path project = dir / "walker.chimeraProject";
	CHECK(session.run("saveProject", {project.string()}, error).has_value());
	CHECK(d.until([&] { return session.projectPath.get() == project.string() && session.hasProject.get(); }, 20));
	/* played ahead, with a button held up to the last frame */
	for (int i = 0; i < 6; i++) session.run("frameAdvance", {}, error);
	session.key("Down", true);
	for (int i = 0; i < 4; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 10; }, 20));
	session.key("Down", false);
	CHECK(roll.frameCount.get() == 10 && inputs.size() == 10);
	CHECK(branches.run("create", {}, error).has_value());
	CHECK(d.until([&] { return branches.made.get() >= 1; }, 20));
	session.run("saveProject", {}, error);
	CHECK(d.until([&] { return !session.unsaved.get(); }, 20));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	const int64_t opens = session.opens.get();
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session.opens.get() > opens && session.projectPath.get() == project.string(); }, 60));
	CHECK(branches.count.get() == 1);
	static std::atomic<int64_t> ran{0};
	session.onMachineWait([&](ce_session *s) {
		if (s != nullptr) ce_session_add_frame_watch(s, [](void *, ce_session *) { ran.fetch_add(1); }, nullptr);
	});
	ran.store(0);
	CHECK(branches.run("load", {int64_t{0}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 10; }, 30));
	d.until([] { return false; }, 0.3);
	/* The picture a branch kept is shown at the size the machine's frames
	 * are, so View > Window Size sizes the window by it as by any other
	 * frame (issue 688). Loaded from a reopened project, the branch has only
	 * the picture its state's note kept, which said the picture's shape and
	 * not its size: the synthetic core's 128x120 picture, shown at its
	 * declared 256x240, came back to be shown at 128x120, and a core drawing
	 * at three times its size grew the window to three times what Window
	 * Size said. */
	auto shownAfterLoad = [&](const char *what) {
		Picture::Frame shown;
		session.screen.takeIfNewer(0, shown);
		std::printf("branch after reopen: loaded from its state (%lld frames run), %s picture %dx%d shown at %gx%g\n",
			static_cast<long long>(ran.load()), what, shown.width, shown.height, shown.shownWidth, shown.shownHeight);
		CHECK(ran.load() == 0);    /* the state's load, not a replay, whose frames would draw their own pictures */
		CHECK(shown.width == 128 && shown.height == 120);
		CHECK(shown.shownWidth == 256 && shown.shownHeight == 240);
	};
	shownAfterLoad("its");
	/* and a note written before, with the shape alone: the machine's own size at that shape */
	{
		const fs::path cache = dir / "cache";
		int notes = 0;
		std::error_code ec;
		for (fs::recursive_directory_iterator it(cache, ec), end; !ec && it != end; it.increment(ec))
		{
			if (it->path().extension() != ".note") continue;
			std::ifstream in(it->path(), std::ios::binary);
			std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			in.close();
			const size_t at = all.find("\npicture ");
			const size_t lineEnd = at == std::string::npos ? at : all.find('\n', at + 1);
			if (lineEnd == std::string::npos) continue;
			std::istringstream words(all.substr(at + 9, lineEnd - at - 9));
			std::string w, h, aspect;
			words >> w >> h >> aspect;
			all = all.substr(0, at) + "\npicture " + w + " " + h + " " + aspect + all.substr(lineEnd);
			std::ofstream(it->path(), std::ios::binary | std::ios::trunc) << all;
			notes++;
		}
		std::printf("branch after reopen: %d note(s) written again as before issue 688\n", notes);
		CHECK(notes >= 1);
	}
	CHECK(session.run("seek", {int64_t{3}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 3 && session.seekingTo.get() == -1; }, 30));
	ran.store(0);
	CHECK(branches.run("load", {int64_t{0}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 10; }, 30));
	d.until([] { return false; }, 0.3);
	shownAfterLoad("an older note's");
	/* the movie holds the frames the machine ran, and the counter counts both the same way */
	CHECK(roll.frameCount.get() == 10 && inputs.size() == 10);
	CHECK(session.frame.get() <= roll.frameCount.get());
	CHECK(session.frameCounterText.get() == "10/9 (Finished)");
	session.recordingMode.set(true);
	CHECK(session.frameCounterText.get() == "10/9");
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* TAStudio's settings for playing, saving, copying, markers and branches,
 * and the project's changes not saved yet: marked by every kind of edit,
 * cleared by a save, saved by the autosave when it comes round */
bool tastudioSettings(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-tastudio-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	std::string error;
	session.backupFolder.set((dir / "backup").string());
	auto backups = [&] {
		int64_t n = 0;
		std::error_code ec;
		for (fs::directory_iterator it(dir / "backup", ec), end; !ec && it != end; it.increment(ec)) n++;
		return n;
	};
	auto saved = [&] {
		session.run("saveProject", {}, error);
		return d.until([&] { return !session.unsaved.get(); }, 20);
	};
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 1; }, 20));
	const fs::path project = dir / "walker.chimeraProject";
	CHECK(session.run("saveProject", {project.string()}, error).has_value());
	CHECK(d.until([&] { return session.projectPath.get() == project.string() && session.hasProject.get(); }, 20));
	CHECK(!session.unsaved.get());
	/* frames run past the movie's end are a change */
	session.key("Down", true);
	for (int i = 0; i < 19; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 20; }, 20));
	session.key("Down", false);
	CHECK(d.until([&] { return session.unsaved.get(); }, 5));
	CHECK(saved());
	/* an edit; and a save by hand writes a backup as well when asked */
	roll.run("paint", {int64_t{2}, int64_t{3}, int64_t{4}, true}, error);
	CHECK(session.unsaved.get());
	session.backupOnSave.set(true);
	CHECK(saved());
	CHECK(d.until([&] { return backups() == 1; }, 20));
	session.backupOnSave.set(false);
	/* a marker keeps its frame's state, or not; one named again keeps what it kept */
	RowModel *markerRows = nullptr;
	for (const auto &r : roll.rowLists())
		if (r.name == "markers") markerRows = r.model;
	CHECK(markerRows != nullptr);
	if (markerRows == nullptr) return false;
	auto keeps = [&](int64_t frame) {
		for (int64_t i = 0; i < markerRows->rowCount(); i++)
		{
			int64_t f = -1;
			bool k = false;
			if (fromValue(markerRows->cell(i, 0), f) && f == frame && fromValue(markerRows->cell(i, 2), k)) return k ? 1 : 0;
		}
		return -1;
	};
	roll.markersKeepStates.set(false);
	CHECK(roll.run("addMarker", {int64_t{5}, std::string("five")}, error).has_value() && keeps(5) == 0);
	/* the list is told the row of the marker put, to show it (issue 487):
	 * after the run's start, and its last input and end where they are */
	{
		RowModel *rows = nullptr;
		for (const auto &r : roll.rowLists())
			if (r.name == "markers") rows = r.model;
		int64_t at = -1;
		for (int64_t r = 0; r < rows->rowCount(); r++)
			if (rows->cell(r, 0) == Value(int64_t{5}) && rows->cell(r, 1) == Value(std::string("five"))) at = r;
		CHECK(at > 0 && roll.markerAddedRow.get() == at);
	}
	CHECK(session.unsaved.get());
	roll.markersKeepStates.set(true);
	CHECK(roll.run("addMarker", {int64_t{5}, std::string("named again")}, error).has_value() && keeps(5) == 0);
	CHECK(roll.run("addMarker", {int64_t{6}, std::string("six")}, error).has_value() && keeps(6) == 1);
	/* TAStudio's Set Markers and Remove Markers, on the frames picked */
	CHECK(roll.run("addMarkers", {int64_t{6}, int64_t{8}}, error) == Value(int64_t{3}) && roll.markerCount.get() == 4 && keeps(7) == 1 && keeps(8) == 1);
	CHECK(roll.run("removeMarkers", {int64_t{6}, int64_t{7}}, error) == Value(int64_t{2}) && keeps(6) == -1 && keeps(7) == -1);
	CHECK(keeps(5) == 0 && keeps(8) == 1 && roll.run("removeMarkers", {int64_t{8}, int64_t{9}}, error) == Value(int64_t{1}) && roll.markerCount.get() == 1);
	CHECK(!roll.run("addMarkers", {int64_t{3}, int64_t{2}}, error).has_value());
	/* several picked in the markers list taken off at once, as one step; the
	 * run's own stay (issue 494) */
	CHECK(roll.run("addMarkers", {int64_t{6}, int64_t{7}}, error) == Value(int64_t{2}) && roll.markerCount.get() == 3);
	{
		RowModel *rows = nullptr;
		for (const auto &r : roll.rowLists())
			if (r.name == "markers") rows = r.model;
		auto rowOf = [&](int64_t frame) {
			for (int64_t r = 0; r < rows->rowCount(); r++)
				if (rows->cell(r, 0) == Value(frame)) return r;
			return int64_t{-1};
		};
		const std::string picked = std::to_string(rowOf(0)) + "," + std::to_string(rowOf(7)) + "," + std::to_string(rowOf(5));
		CHECK(roll.run("removeMarkerRows", {picked}, error) == Value(int64_t{2}) && roll.markerCount.get() == 1);
		CHECK(keeps(5) == -1 && keeps(6) == 1 && keeps(7) == -1);
		CHECK(roll.run("undo", {}, error).has_value() && roll.markerCount.get() == 3 && keeps(5) == 0 && keeps(7) == 1);
		CHECK(!roll.run("removeMarkerRows", {std::to_string(rowOf(0))}, error).has_value() &&
			error == "frame 0's marker is the run's own: it cannot be removed" && roll.markerCount.get() == 3);
		CHECK(!roll.run("removeMarkerRows", {std::string("99")}, error).has_value() && error == "the markers list has no row 99");
		CHECK(roll.run("removeMarkers", {int64_t{6}, int64_t{7}}, error) == Value(int64_t{2}) && roll.markerCount.get() == 1);
	}
	/* a double click on a frame number (issue 436): the person's marker there is edited, its text handed back;
	 * a frame with none gets an unnamed one */
	CHECK(roll.run("setMarkerAt", {int64_t{5}}, error) == Value(std::string("named again")) && roll.markerCount.get() == 1);
	CHECK(roll.run("setMarkerAt", {int64_t{9}}, error) == Value() && roll.markerCount.get() == 2 && keeps(9) == 1 &&
		roll.run("markerAt", {int64_t{9}}, error) == Value(std::string()));
	CHECK(roll.run("removeMarkers", {int64_t{9}, int64_t{9}}, error) == Value(int64_t{1}) && roll.markerCount.get() == 1);
	roll.run("addMarker", {int64_t{6}, std::string("six")}, error);
	/* the run's own markers, as Chimera's: Run end on the last frame, Last
	 * input on the last press, following each edit; not removable */
	{
		const int64_t end = inputs.size() - 1, was = roll.lastInputFrame.get();
		RowModel &frames = *roll.rowLists()[0].model;
		CHECK(roll.runEndFrame.get() == end && was <= end && !frames.rowNote(0).size());
		CHECK((frames.rowFlags(end) & PianoRollViewModel::kPermanent) != 0 && (frames.rowFlags(0) & PianoRollViewModel::kPermanent) != 0);
		/* two empty frames put in after the end: the run ends there, its input does not */
		roll.run("insertFrames", {end + 1, int64_t{2}}, error);
		CHECK(roll.runEndFrame.get() == end + 2 && roll.lastInputFrame.get() == was);
		roll.run("toggle", {end + 2, int64_t{0}}, error);
		CHECK(roll.lastInputFrame.get() == end + 2);
		roll.run("toggle", {end + 2, int64_t{0}}, error);
		CHECK(roll.lastInputFrame.get() == was);
		roll.run("undo", {}, error);
		roll.run("undo", {}, error);
		roll.run("undo", {}, error);
		CHECK(roll.runEndFrame.get() == end && inputs.size() == end + 1);
		CHECK(!roll.run("removeMarker", {end}, error) && error.find("the run's own") != std::string::npos);
		CHECK(!roll.run("removeMarker", {int64_t{0}}, error));
		CHECK(std::get<int64_t>(*roll.run("nextMarker", {end - 1}, error)) == end);
		/* a marker of the person's may share their frame, beside them */
		roll.run("addMarker", {end, std::string("mine")}, error);
		CHECK(roll.markerCount.get() == 3 && frames.rowNote(end) == "mine");
		/* the run's own markers moved as frames are added are where a list made afresh puts them: Run end
		 * past the person's marker on its old frame (issue 568: they are moved, the list is not made again) */
		{
			auto listed = [&] {
				std::vector<std::tuple<int64_t, std::string, bool>> l;
				for (int64_t i = 0; i < markerRows->rowCount(); i++)
				{
					int64_t f = -1;
					std::string text;
					bool permanent = false;
					fromValue(markerRows->cell(i, 0), f);
					fromValue(markerRows->cell(i, 1), text);
					fromValue(markerRows->cell(i, 3), permanent);
					l.emplace_back(f, text, permanent);
				}
				return l;
			};
			roll.run("insertFrames", {end + 1, int64_t{2}}, error);
			const auto moved = listed();
			CHECK(roll.runEndFrame.get() == end + 2 && std::get<0>(moved.back()) == end + 2 && std::get<2>(moved.back()));
			/* a marker set and taken off makes the list afresh */
			roll.run("addMarker", {int64_t{1}, std::string("x")}, error);
			roll.run("removeMarker", {int64_t{1}}, error);
			CHECK(listed() == moved);
			for (int i = 0; i < 3; i++) roll.run("undo", {}, error);
			CHECK(roll.runEndFrame.get() == end && inputs.size() == end + 1 && roll.markerCount.get() == 3);
		}
		CHECK(roll.run("removeMarker", {end}, error).has_value() && roll.markerCount.get() == 2);
	}
	/* Copy: a line a frame, as the movie has them; with their numbers when asked */
	CHECK(roll.run("copyFrames", {int64_t{2}, int64_t{3}}, error).has_value());
	const std::string plain = roll.clipboardText.get();
	const std::vector<std::string> lines = inputs.lines(2, 3);
	CHECK(lines.size() == 2 && plain == lines[0] + "\n" + lines[1] + "\n" && plain[0] == '|');
	roll.copyFrameNumbers.set(true);
	roll.run("copyFrames", {int64_t{2}, int64_t{3}}, error);
	const std::string numbered = roll.clipboardText.get();
	CHECK(numbered == "00002 " + lines[0] + "\n00003 " + lines[1] + "\n");
	roll.copyFrameNumbers.set(false);
	/* pasted from text: a line that is not a frame's input pastes nothing */
	const uint64_t at10 = roll.frameBits(10).low(), at11 = roll.frameBits(11).low(), at2 = roll.frameBits(2).low(), at3 = roll.frameBits(3).low();
	CHECK(at2 != at10);
	CHECK(!roll.run("pasteText", {int64_t{10}, std::string("12 nothing\n"), false}, error).has_value());
	CHECK(roll.frameBits(10).low() == at10 && roll.frameBits(11).low() == at11);
	/* lines copied with their frame numbers paste as the frames they were, as Chimera's now does */
	CHECK(PianoRollViewModel::withoutFrameNumber("00002 |..U.....|") == "|..U.....|" &&
		PianoRollViewModel::withoutFrameNumber("  17   |A|") == "|A|" && PianoRollViewModel::withoutFrameNumber("17|A|") == "|A|" &&
		PianoRollViewModel::withoutFrameNumber("00002\t|A|") == "|A|" && PianoRollViewModel::withoutFrameNumber("    |A|") == "|A|" &&
		PianoRollViewModel::withoutFrameNumber("x 2 |A|") == "x 2 |A|" && PianoRollViewModel::withoutFrameNumber("|..U.....|") == "|..U.....|");
	error.clear();
	CHECK(roll.run("pasteText", {int64_t{10}, numbered, false}, error).has_value() && error.empty());
	CHECK(roll.frameBits(10).low() == at2 && roll.frameBits(11).low() == at3);
	roll.run("undo", {}, error);
	CHECK(roll.frameBits(10).low() == at10 && roll.frameBits(11).low() == at11);
	error.clear();
	CHECK(roll.run("pasteText", {int64_t{10}, plain, false}, error).has_value() && error.empty());
	CHECK(roll.frameBits(10).low() == at2 && roll.frameBits(11).low() == at3 && inputs.size() == 20);
	/* Windows line ends, put in */
	CHECK(roll.run("pasteText", {int64_t{0}, lines[0] + "\r\n" + lines[1] + "\r\n", true}, error).has_value());
	CHECK(inputs.size() == 22 && roll.frameBits(0).low() == at2 && roll.frameBits(1).low() == at3);
	/* following the current frame, the four ways TAStudio scrolls to it */
	{
		auto seekTo = [&](int64_t f) {
			session.run("seek", {f}, error);
			return d.until([&] { return session.frame.get() == f && roll.currentFrame.get() == f; }, 20);
		};
		roll.visibleFrames.set(5);
		roll.topFrame.set(0);
		CHECK(seekTo(12) && roll.topFrame.get() == 8);
		CHECK(seekTo(3) && roll.topFrame.get() == 3);
		CHECK(seekTo(5) && roll.topFrame.get() == 3);
		roll.followScroll.set("top");
		CHECK(seekTo(20) && roll.topFrame.get() == 20);
		roll.followScroll.set("center");
		CHECK(seekTo(10) && roll.topFrame.get() == 8);
		CHECK(seekTo(11) && roll.topFrame.get() == 8);
		roll.followAlways.set(true);
		CHECK(seekTo(12) && roll.topFrame.get() == 10);
		roll.followAlways.set(false);
		roll.followScroll.set("bottom");
		CHECK(seekTo(20) && roll.topFrame.get() == 16);
		roll.followScroll.set("near");
		/* turned on with the machine paused, it goes to the current frame at
		 * once, not at the next frame run (issue 486) */
		roll.followPlayback.set(false);
		roll.topFrame.set(0);
		CHECK(seekTo(18) && roll.topFrame.get() == 0);
		roll.followPlayback.set(true);
		CHECK(roll.topFrame.get() == 14);
		roll.visibleFrames.set(0);
	}
	/* Chimera's marker list colours: the marker the machine is at or past,
	 * and a marker's frame in the greenzone's or the lag's colour once run */
	{
		auto zone = [&](int64_t frame) {
			for (int64_t i = 0; i < markerRows->rowCount(); i++)
			{
				int64_t f = -1;
				bool permanent = true;
				std::string z;
				if (fromValue(markerRows->cell(i, 0), f) && f == frame && fromValue(markerRows->cell(i, 3), permanent) && !permanent &&
					fromValue(markerRows->cell(i, 4), z))
					return z;
			}
			return std::string("?");
		};
		auto seekTo = [&](int64_t f) {
			session.run("seek", {f}, error);
			return d.until([&] { return session.frame.get() == f && roll.currentFrame.get() == f; }, 20);
		};
		CHECK(roll.lastInputFrame.get() > 8 && roll.markerCount.get() == 2);
		/* an edit before them, the machine left where it is: their frames are not run as they stand */
		session.autoRestore.set(false);
		roll.run("toggle", {int64_t{3}, int64_t{0}}, error);
		CHECK(d.until([&] { return roll.greenEnd.get() <= 4; }, 20));
		CHECK(zone(5) == "" && zone(6) == "");
		int markerChanges = 0;
		Connection markerWatch = markerRows->changed.connect([&](int64_t, int64_t) { markerChanges++; });
		CHECK(seekTo(8) && roll.greenEnd.get() >= 8 && markerChanges > 0);
		CHECK(zone(5) == "green" && zone(6) == "green");
		CHECK(roll.currentMarker.get() == 6);
		CHECK(seekTo(5) && roll.currentMarker.get() == 5);
		CHECK(seekTo(4) && roll.currentMarker.get() == 0);
		/* a lag frame's marker, in the lag's colour (this game reads its
		 * input every frame: the flag is set here) */
		inputs.setLag(6, true);
		CHECK(zone(6) == "lag" && zone(5) == "green");
		inputs.setLag(6, false);
		roll.run("toggle", {int64_t{3}, int64_t{0}}, error);
		session.autoRestore.set(true);
		CHECK(roll.markerCount.get() == 2);
	}
	/* pause at the movie's end: once, and played on from there it goes on */
	session.pauseAtEnd.set(true);
	session.run("seek", {int64_t{15}}, error);
	CHECK(d.until([&] { return session.frame.get() == 15; }, 20));
	session.run("play", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 22 && !session.running.get(); }, 20));
	d.until([] { return false; }, 0.3);
	CHECK(session.frame.get() == 22 && !session.running.get());
	session.run("play", {}, error);
	CHECK(d.until([&] { return session.frame.get() > 26; }, 20));
	session.run("pause", {}, error);
	CHECK(d.until([&] { return !session.running.get(); }, 5));
	session.pauseAtEnd.set(false);
	/* rewind goes back its step, and its fast step while fast forwarding */
	session.run("seek", {int64_t{20}}, error);
	CHECK(d.until([&] { return session.frame.get() == 20; }, 20));
	session.rewindStep.set(3);
	session.holdRewind(true);
	CHECK(d.until([&] { return session.frame.get() == 17; }, 20));
	session.holdRewind(false);
	session.rewindStepFast.set(5);
	session.holdFastForward(true);
	session.holdRewind(true);
	CHECK(d.until([&] { return session.frame.get() == 12; }, 20));
	session.holdRewind(false);
	session.holdFastForward(false);
	d.until([] { return false; }, 0.2);
	CHECK(session.frame.get() == 12);
	session.rewindStep.set(1);
	session.rewindStepFast.set(4);
	/* a branch made is a change; the old way of loading one only goes to its frame */
	CHECK(saved());
	CHECK(branches.run("create", {}, error).has_value());
	CHECK(d.until([&] { return branches.made.get() == 1; }, 20));
	CHECK(session.unsaved.get());
	CHECK(saved());
	roll.run("toggle", {int64_t{1}, int64_t{4}}, error);
	const std::string edited = inputs.text();
	session.run("seek", {int64_t{3}}, error);
	CHECK(d.until([&] { return session.frame.get() == 3; }, 20));
	branches.oldControlScheme.set(true);
	CHECK(branches.run("load", {int64_t{0}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 12; }, 20));
	CHECK(inputs.text() == edited);
	branches.oldControlScheme.set(false);
	/* a column hidden is a change, as Chimera flags it */
	CHECK(saved());
	CHECK(roll.run("hideColumn", {session.buttonNames()[7]}, error).has_value() && session.unsaved.get());
	roll.run("showColumn", {session.buttonNames()[7]}, error);
	/* a marker is a change */
	CHECK(saved());
	CHECK(roll.run("addMarker", {int64_t{3}, std::string("autosaved")}, error).has_value() && session.unsaved.get());
	/* the autosave: the project saved by itself */
	session.autosaveSeconds.set(1);
	CHECK(d.until([&] { return !session.unsaved.get(); }, 20));
	{
		const char *err = nullptr;
		ce_project *p = ce_project_open(project.string().c_str(), &err);
		bool found = false;
		for (int32_t i = 0; p != nullptr && i < ce_project_marker_count(p); i++)
			found = found || (ce_project_marker_frame(p, i) == 3 && std::string(ce_project_marker_text(p, i)) == "autosaved");
		CHECK(found);
		if (p != nullptr) ce_project_free(p);
	}
	/* as a backup: one written, and the project still unsaved */
	session.autosaveAsBackup.set(true);
	const int64_t before = backups();
	roll.run("toggle", {int64_t{2}, int64_t{4}}, error);
	CHECK(d.until([&] { return backups() > before; }, 20));
	CHECK(session.unsaved.get());
	session.autosaveSeconds.set(0);
	session.autosaveAsBackup.set(false);
	/* a column's Auto-hold while the game plays: held, fired, or its own
	 * pattern, as "Choose pattern" says; kept in the project as Chimera's
	 * column emphasis */
	{
		const std::string a = session.buttonNames()[4];
		session.autofireSkipsLag.set(false);
		auto recorded = [&](int n) {
			const int64_t end = inputs.size();
			session.run("seek", {end}, error);
			d.until([&] { return session.frame.get() == end; }, 20);
			for (int i = 0; i < n; i++) session.run("frameAdvance", {}, error);
			d.until([&] { return session.frame.get() == end + n; }, 20);
			std::string bits;
			for (int64_t f = end; f < end + n; f++) bits += (inputs.at(f).low() >> 4 & 1) ? '1' : '0';
			return bits;
		};
		CHECK(roll.run("toggleAutoHold", {a}, error) == Value(true));
		CHECK(recorded(4) == "1111");
		roll.patternKind.set("autofire");
		CHECK(recorded(4) == "1010");
		roll.patternKind.set("custom");
		CHECK(roll.run("setPattern", {a, std::string("On x2, Off x1"), int64_t{0}, false}, error).has_value());
		CHECK(recorded(6) == "110110");
		roll.patternKind.set("hold");
		CHECK(roll.run("toggleAutoHold", {a}, error) == Value(false));
		CHECK(recorded(3) == "000");
		CHECK(roll.run("toggleAutoHold", {a}, error) == Value(true));
		session.autofireSkipsLag.set(true);
	}
	/* a control's pattern is kept in the project, as Chimera keeps it */
	CHECK(roll.run("setPattern", {session.buttonNames()[4], std::string("On x3, Off x2"), int64_t{0}, false}, error).has_value());
	roll.lagFramesToHide.set(2);
	CHECK(session.unsaved.get() && saved());
	{
		const char *err = nullptr;
		ce_project *p = ce_project_open(project.string().c_str(), &err);
		uint64_t len = 0;
		const char *t = p != nullptr ? ce_project_tastudio_text(p, &len) : nullptr;
		const std::string tastudio = t != nullptr ? std::string(t, static_cast<size_t>(len)) : "";
		CHECK(tastudio.find("\"LagFramesToHide\":2") != std::string::npos && tastudio.find("\"HideWasLagFrames\":false") != std::string::npos);
		CHECK(tastudio.find("\"BoolPatterns\":[") != std::string::npos &&
			tastudio.find("{\"_index\":0,\"SkipsLag\":false,\"Pattern\":[true,true,true,false,false],\"Loop\":0}") != std::string::npos);
		if (p != nullptr) ce_project_free(p);
	}
	/* closed, nothing is unsaved; and a game alone hides no lag frames */
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	CHECK(!session.unsaved.get() && roll.lagFramesToHide.get() == 0);
	/* opened again, the pattern is the project's */
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 60));
	{
		RowModel *patterns = nullptr;
		for (const auto &r : roll.rowLists())
			if (r.name == "patterns") patterns = r.model;
		std::string runs;
		bool skips = true;
		CHECK(patterns != nullptr && d.until([&] { return fromValue(patterns->cell(4, 1), runs) && runs == "On x3, Off x2"; }, 20));
		CHECK(patterns != nullptr && fromValue(patterns->cell(4, 3), skips) && !skips);
		CHECK(patterns != nullptr && fromValue(patterns->cell(3, 1), runs) && runs == "On x1, Off x1");
		CHECK(roll.lagFramesToHide.get() == 2);
		/* and the Auto-hold column is one again */
		RowModel *columns = nullptr;
		for (const auto &r : roll.rowLists())
			if (r.name == "columns") columns = r.model;
		bool held = false;
		CHECK(columns != nullptr && fromValue(columns->cell(4, 3), held) && held);
		CHECK(columns != nullptr && fromValue(columns->cell(3, 3), held) && !held);
		/* the machine started again: still the project's */
		const int64_t opened = session.opens.get();
		session.run("restart", {}, error);
		CHECK(d.until([&] { return session.opens.get() > opened && session.isOpen.get(); }, 60));
		d.until([] { return false; }, 0.2);
		CHECK(patterns != nullptr && fromValue(patterns->cell(4, 1), runs) && runs == "On x3, Off x2");
	}
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* Chimera's Cache Manager, for the project caches: each named by its
 * about.json, its size, a project gone picked out, and removed */
bool cacheManager(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-cache-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "cache");
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	session.cacheFolder.set((dir / "cache").string());
	std::string error;
	const fs::path project = dir / "walker.chimeraProject";
	openGame(session, package, (dir / "walker.testrom").string(), error, project, "Walker");
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	CHECK(d.until([&] { return session.projectPath.get() == project.string() && session.hasProject.get(); }, 20));
	for (int i = 0; i < 10; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 10; }, 20));
	session.run("saveProject", {}, error);
	CHECK(d.until([&] { return session.status.get().rfind("Saved", 0) == 0; }, 20));
	/* while it is open, its cache is in use and stays */
	{
		const std::string id = session.projectId.get();
		CHECK(id.size() >= 8 && fs::is_directory(dir / "cache" / id));
		CacheManagerViewModel open(d);
		open.inUse.set(id);
		open.cacheFolder.set((dir / "cache").string());
		RowModel *r = open.rowLists()[0].model;
		bool inUse = false;
		CHECK(r->rowCount() == 1 && fromValue(r->cell(0, 9), inUse) && inUse);
		CHECK(!open.run("remove", {std::string("0")}, error) && error == "could not remove: Walker (in use)" && fs::is_directory(dir / "cache" / id));
	}
	/* a project never saved to a file (Stop Movie's new one) leaves no cache
	 * behind when it closes; the saved one's stays (issue 504) */
	{
		const std::string saved = session.projectId.get();
		session.run("stopMovie", {}, error);
		CHECK(d.until([&] { return session.hasProject.get() && session.projectPath.get().empty() && session.projectId.get() != saved; }, 20));
		const std::string unsaved = session.projectId.get();
		for (int i = 0; i < 5; i++) session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return fs::is_directory(dir / "cache" / unsaved); }, 20));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get() && session.projectId.get().empty(); }, 20));
		CHECK(!fs::exists(dir / "cache" / unsaved) && fs::is_directory(dir / "cache" / saved));
	}
	/* a cache that never said whose it is: named so, and not an orphan */
	fs::create_directories(dir / "cache" / "00UNNAMED");
	/* another project's cache, its project gone */
	fs::create_directories(dir / "cache" / "00DEADBEEF");
	{
		std::ofstream(dir / "cache" / "00DEADBEEF" / "about.json") << R"({"title": "Gone", "projectPath": "/no/such/gone.chimeraProject", "core": "Synth"})";
		std::ofstream(dir / "cache" / "00DEADBEEF" / "history.bin") << std::string(100, 'z');
	}
	CacheManagerViewModel caches(d);
	caches.cacheFolder.set((dir / "cache").string());
	RowModel *rows = caches.rowLists()[0].model;
	auto text = [&](int64_t row, int32_t col) {
		std::string t;
		fromValue(rows->cell(row, col), t);
		return t;
	};
	auto flag = [&](int64_t row, int32_t col) {
		bool b = false;
		fromValue(rows->cell(row, col), b);
		return b;
	};
	CHECK(rows->rowCount() == 3);
	int64_t walker = -1, gone = -1, unnamed = -1;
	for (int64_t i = 0; i < rows->rowCount(); i++)
	{
		if (text(i, 0) == "Walker") walker = i;
		if (text(i, 0) == "Gone") gone = i;
		if (text(i, 0) == "(a project that never said its name)") unnamed = i;
	}
	CHECK(walker >= 0 && gone >= 0 && unnamed >= 0);
	if (walker < 0 || gone < 0 || unnamed < 0) return false;
	CHECK(!flag(unnamed, 7) && text(gone, 10) == "The project this belongs to is not where it was last seen.");
	CHECK(text(walker, 0) == "Walker" && text(walker, 1) == fs::absolute(project).string() && text(walker, 2) == "Synth" &&
		text(walker, 4) == "walker.testrom" && !flag(walker, 7));
	CHECK(text(gone, 0) == "Gone" && flag(gone, 7));
	std::string orphans;
	CHECK(fromValue(caches.run("orphans", {}, error).value_or(Value()), orphans) && orphans == std::to_string(gone));
	/* the row picked at first: the project used last, not the largest (Chimera issue 369); the open one when one is */
	{
		const auto old = fs::file_time_type::clock::now() - std::chrono::hours(48);
		for (const char *name : {"00DEADBEEF", "00UNNAMED"})
			for (const auto &e : fs::recursive_directory_iterator(dir / "cache" / name)) fs::last_write_time(e.path(), old);
		/* a folder's own time too, where the system lets it be set (Windows' runtime here does not) */
		std::error_code timeEc;
		fs::last_write_time(dir / "cache" / "00DEADBEEF", old, timeEc);
		fs::last_write_time(dir / "cache" / "00UNNAMED", old, timeEc);
		caches.run("refresh", {}, error);
		std::string first;
		CHECK(fromValue(caches.run("firstPick", {}, error).value_or(Value()), first) && fs::path(first).filename().string() != "00DEADBEEF" &&
			fs::path(first).filename().string() != "00UNNAMED" && !first.empty());
		caches.inUse.set("00DEADBEEF");
		caches.run("refresh", {}, error);
		CHECK(fromValue(caches.run("firstPick", {}, error).value_or(Value()), first) && fs::path(first).filename().string() == "00DEADBEEF");
		caches.inUse.set("");
		caches.run("refresh", {}, error);
	}
	CHECK(caches.total.get().find(" in 3 items") != std::string::npos);
	/* what Chimera's window says over the list */
	CHECK(caches.header.get().rfind("3 cached items, ", 0) == 0 &&
		  caches.header.get().find("Everything here can be removed: what it costs is time, never work.\n1 belongs to a project that is no longer where it was (") != std::string::npos);
	/* Chimera's columns: what, the project's id, its file (not found), and what the row means in full */
	CHECK(text(gone, 14) == "Project" && text(gone, 15) == "00DEADBEEF" && text(gone, 16) == "/no/such/gone.chimeraProject   (not found)" &&
		  text(unnamed, 16) == "(never recorded)" && text(gone, 17).size() == 16);
	/* a folder with nothing in it was never used: no date, and older than any */
	CHECK(text(unnamed, 17).empty());
	{
		std::string detail;
		CHECK(fromValue(caches.run("detailOf", {gone}, error).value_or(Value()), detail) &&
			  detail == "The run replays instead of resuming, and its files are asked for once more.\nThe project this belongs to is not where it was last seen.\n"
						"Unlocked: the auto-clean may take this one, oldest first, when the cache is over its limit.\nProject file: /no/such/gone.chimeraProject\nCache: " +
							(dir / "cache" / "00DEADBEEF").string());
		/* ticked by their places on disk, which survive a sort */
		std::string folders, places, costs;
		CHECK(fromValue(caches.run("folders", {std::string("orphans")}, error).value_or(Value()), folders) &&
			  folders == "[" + json::quote((dir / "cache" / "00DEADBEEF").string()) + "]");
		CHECK(fromValue(caches.run("placesOf", {folders}, error).value_or(Value()), places) && places == std::to_string(gone));
		CHECK(fromValue(caches.run("costs", {places}, error).value_or(Value()), costs) &&
			  costs == "{\"count\": 1, \"size\": \"0 KB\", \"costs\": \"The run replays instead of resuming, and its files are asked for once more.\"}");
		/* sorted by a heading: by name least first, again the other way; size and date start largest */
		caches.run("sortBy", {int64_t{2}}, error);
		CHECK(caches.sortColumn.get() == 2 && caches.sortAscending.get() && text(0, 0) == "(a project that never said its name)");
		caches.run("sortBy", {int64_t{2}}, error);
		CHECK(!caches.sortAscending.get() && text(0, 0) == "Walker");
		caches.run("sortBy", {int64_t{9}}, error);
		CHECK(caches.sortColumn.get() == 9 && !caches.sortAscending.get());
		/* a project row's own greenzone budgets, kept beside its cache, as Chimera's Greenzone budgets... offers them */
		int64_t goneNow = -1;
		for (int64_t i = 0; i < rows->rowCount(); i++)
			if (text(i, 0) == "Gone") goneNow = i;
		CHECK(caches.run("projectOf", {goneNow}, error) == Value(std::string("{\"id\": \"00DEADBEEF\", \"title\": \"Gone\"}")));
		CHECK(caches.run("budgetsOf", {std::string("00DEADBEEF")}, error) == Value(std::string("{\"memoryMb\": 0, \"maxNearStride\": 0}")));
		CHECK(caches.run("setBudgetsOf", {std::string("00DEADBEEF"), int64_t{512}, int64_t{2}}, error).has_value() &&
			  caches.run("budgetsOf", {std::string("00DEADBEEF")}, error) == Value(std::string("{\"memoryMb\": 512, \"maxNearStride\": 2}")));
		CHECK(caches.run("setBudgetsOf", {std::string("00DEADBEEF"), int64_t{0}, int64_t{0}}, error).has_value() &&
			  !fs::exists(dir / "cache" / "00DEADBEEF" / "budgets.json"));
		CHECK(!caches.run("setBudgetsOf", {std::string("../x"), int64_t{512}, int64_t{2}}, error));
		for (int64_t i = 0; i < rows->rowCount(); i++)
		{
			if (text(i, 0) == "Walker") walker = i;
			if (text(i, 0) == "Gone") gone = i;
			if (text(i, 0) == "(a project that never said its name)") unnamed = i;
		}
	}
	CHECK(caches.run("remove", {orphans}, error) == Value(int64_t{1}));
	CHECK(rows->rowCount() == 2 && !fs::exists(dir / "cache" / "00DEADBEEF"));
	CHECK(!caches.run("remove", {std::string("7")}, error) && error == "no row 7");
	/* sizes as Chimera writes them */
	CHECK(CacheManagerViewModel::sizeText(1536) == "2 KB" && CacheManagerViewModel::sizeText(12) == "0 KB" && CacheManagerViewModel::sizeText(0).empty() &&
		  CacheManagerViewModel::sizeText(3 * 1024 * 1024 / 2) == "1.5 MB" && CacheManagerViewModel::sizeText(5ull << 30) == "5.0 GB");

	/* the limit that applies, as Chimera's: the setting, unless the disk is
	 * short of its floor; then what gives the floor back, never below a gigabyte */
	{
		const uint64_t gb = 1024ull * 1024ull * 1024ull;
		CHECK(CacheManagerViewModel::effectiveLimit(100 * gb, 20 * gb, 50 * gb, 30 * gb) == 100 * gb);
		CHECK(CacheManagerViewModel::effectiveLimit(100 * gb, 20 * gb, 10 * gb, 15 * gb) == 5 * gb);
		CHECK(CacheManagerViewModel::effectiveLimit(100 * gb, 20 * gb, 2 * gb, 10 * gb) == gb);
		CHECK(CacheManagerViewModel::effectiveLimit(gb / 2, 20 * gb, 2 * gb, 10 * gb) == gb / 2);
	}
	/* locks, the limit and the auto-clean, counted in hundreds of bytes: the
	 * oldest unlocked go first, never the newest, the spared or what is in
	 * use; unsaved work starts locked */
	{
		const fs::path root = dir / "limits", cache = root / "cache", kept = root / "recovery";
		auto entry = [&](const fs::path &folder, size_t bytes, int hoursAgo) {
			fs::create_directories(folder);
			std::ofstream(folder / "data.bin", std::ios::binary) << std::string(bytes, 'x');
			fs::last_write_time(folder / "data.bin", fs::file_time_type::clock::now() - std::chrono::hours(hoursAgo));
		};
		entry(cache / "C1", 200, 30);
		std::ofstream(cache / "C1" / "about.json") << R"({"title": "One"})";
		fs::last_write_time(cache / "C1" / "about.json", fs::file_time_type::clock::now() - std::chrono::hours(30));
		entry(cache / "C2", 150, 20);
		std::ofstream(cache / "C2" / "about.json") << R"({"title": "Two"})";
		fs::last_write_time(cache / "C2" / "about.json", fs::file_time_type::clock::now() - std::chrono::hours(20));
		entry(cache / "C3", 100, 1);
		entry(kept / "R1", 200, 40);
		std::ofstream(kept / "R1" / "session.json") << R"({"processId": 2147483000, "processStarted": 5, "projectPath": "/no/such/gone2.chimeraProject"})";
		fs::last_write_time(kept / "R1" / "session.json", fs::file_time_type::clock::now() - std::chrono::hours(40));
		CacheManagerViewModel limits(d);
		limits.unitBytes = 100;
		limits.freeSpaceAt = [](const std::string &) { return UINT64_MAX; };
		limits.autoClean.set(false);
		limits.limitGb.set(6);
		limits.floorGb.set(0);
		limits.cacheFolder.set(cache.string());
		limits.recoveryFolder.set(kept.string());
		RowModel *lr = limits.rowLists()[0].model;
		auto rowOf = [&](const std::string &title) {
			for (int64_t i = 0; i < lr->rowCount(); i++)
			{
				std::string t;
				fromValue(lr->cell(i, 0), t);
				if (t == title) return std::to_string(i);
			}
			return std::string("-1");
		};
		auto cellText = [&](const std::string &row, int32_t col) {
			std::string t;
			fromValue(lr->cell(std::stoll(row), col), t);
			return t;
		};
		auto cellFlag = [&](const std::string &row, int32_t col) {
			bool b = false;
			fromValue(lr->cell(std::stoll(row), col), b);
			return b;
		};
		auto wouldGo = [&] {
			std::string list;
			fromValue(limits.run("wouldGo", {}, error).value_or(Value()), list);
			return list;
		};
		CHECK(lr->rowCount() == 4);
		const std::string unsaved = rowOf("Unsaved work: gone2");
		CHECK(unsaved != "-1" && cellText(unsaved, 11) == "Unsaved work" && cellFlag(unsaved, 12) && cellFlag(unsaved, 7));
		CHECK(cellText(rowOf("One"), 11) == "Project cache" && !cellFlag(rowOf("One"), 12));
		/* 776 bytes (One 216, Two 166, Three 100, the work 294) against 600: the oldest unlocked
		 * goes, One, and that is enough; the newest and the locked work stay */
		CHECK(wouldGo() == rowOf("One"));
		CHECK(limits.overLimit.get() == "That is 0 KB over. Nothing is enforcing it while the auto-clean is off; Clean Now applies it once.");
		/* One locked: only Two may go, and that is not enough */
		CHECK(limits.run("toggleLock", {rowOf("One")}, error) == Value(true));
		/* the folder as JSON writes it (a Windows path's backslashes doubled) */
		CHECK(cellFlag(rowOf("One"), 12) && readFile(cache / "cache-locks.json").find(json::write(json::Json::string((cache / "C1").string()))) != std::string::npos);
		CHECK(wouldGo() == rowOf("Two"));
		CHECK(limits.overLimit.get().find("cannot be met without unlocking something") != std::string::npos);
		/* unlocked again: back to its kind's default, written down nowhere */
		CHECK(limits.run("toggleLock", {rowOf("One")}, error) == Value(false));
		CHECK(!cellFlag(rowOf("One"), 12) && readFile(cache / "cache-locks.json") == "{}");
		/* the auto-clean does nothing while it is off */
		CHECK(limits.run("runAutoClean", {std::string("C1")}, error) == Value(std::string()));
		CHECK(lr->rowCount() == 4);
		/* the unsaved work unlocked; on, sparing the project just closed (One): the old work goes,
		 * the oldest there is, and then the cache is under */
		CHECK(limits.run("toggleLock", {unsaved}, error) == Value(false));
		limits.autoClean.set(true);
		CHECK(limits.run("runAutoClean", {std::string("C1")}, error) == Value(std::string("Cache auto-clean freed 0 KB")));
		CHECK(!fs::exists(kept / "R1") && fs::exists(cache / "C1") && fs::exists(cache / "C2") && fs::exists(cache / "C3"));
		CHECK(lr->rowCount() == 3 && limits.overLimit.get().empty());
		/* a lock whose place is gone is dropped from the book the next time it is written */
		CHECK(limits.run("toggleLock", {rowOf("One")}, error) == Value(true));
		CHECK(readFile(cache / "cache-locks.json").find("R1") == std::string::npos);
		/* the disk short of its floor sets the limit, and says so */
		limits.floorGb.set(50);
		limits.freeSpaceAt = [](const std::string &) { return uint64_t{4000}; };
		limits.limitGb.set(2);
		CHECK(limits.overLimit.get().rfind("The disk has 4 KB free and is to be left 50 GB free, so the cache is being held to 0 KB "
			"rather than to the 2 GB asked for (it is never held to less than that because of the disk)", 0) == 0);
		/* Clean Now applies the limit whatever the auto-clean says: 482 bytes against 100, but One
		 * and Two locked and Three the newest */
		limits.autoClean.set(false);
		CHECK(limits.run("toggleLock", {rowOf("One") + "," + rowOf("Two")}, error) == Value(true));
		CHECK(limits.run("cleanNow", {}, error) == Value(int64_t{0}));
		CHECK(limits.status.get() == "Over the limit, and nothing left may be taken: what remains is locked, in use, or the run last worked on.");
		CHECK(limits.run("toggleLock", {rowOf("One")}, error) == Value(false));
		CHECK(limits.run("cleanNow", {}, error) == Value(int64_t{1}));
		CHECK(!fs::exists(cache / "C1") && fs::exists(cache / "C2") && fs::exists(cache / "C3"));
		CHECK(limits.status.get() == "Removed 1 of the oldest unlocked items, freeing 0 KB.");
		/* unsaved work a window is still writing is in use: never removed */
		entry(kept / "R2", 10, 1);
		std::ofstream(kept / "R2" / "session.json") << "{\"processId\": " << currentProcessId() << ", \"processStarted\": " << processStarted(currentProcessId()) << "}";
		limits.run("refresh", {}, error);
		CHECK(cellFlag(rowOf("Unsaved work"), 9));
		CHECK(!limits.run("remove", {rowOf("Unsaved work")}, error) && error == "could not remove: Unsaved work (in use)" && fs::exists(kept / "R2"));
		std::string named;
		CHECK(fromValue(limits.run("titles", {rowOf("Unsaved work")}, error).value_or(Value()), named) && named.rfind("- Unsaved work (", 0) == 0);
	}
	removeTree(dir);
	return true;
}

/* Chimera's Reproducible Media Maker: a folder packed into one file whose
 * SHA-1 is the same however the folder's files were copied; a core's
 * recipe used for a folder it was written for */
bool mediaMaker()
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-media-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	const fs::path game = dir / "My Game";
	fs::create_directories(game / "data");
	{
		std::ofstream(game / "readme.txt") << "hello";
		std::ofstream(game / "data" / "level.bin") << std::string(3000, 'x');
	}
	ManualDispatcher d;
	const std::string discRecipe = R"({"id": "disc", "label": "test disc", "format": "iso9660", "when": {"rootFile": "BOOT.BIN"},
		"systemArea": [{"at": 0, "u32be": 1}, {"at": 12, "u32be": "lastSector"}]})";
	MediaMakerViewModel maker(d, [&] { return std::vector<MediaMakerViewModel::Recipe>{{"Synth", "test disc", discRecipe}}; });
	std::string error;
	/* the file beside the folder, named after it, in step with the shape */
	CHECK(maker.run("setFolder", {game.string() + "/"}, error).has_value() && maker.folder.get() == game.string());
	CHECK(maker.output.get() == (dir / "My Game.zip").string());
	maker.format.set(2);
	CHECK(maker.output.get() == (dir / "My Game.img").string() && maker.formatHelp.get().rfind("A 1.44 MB floppy", 0) == 0);
	maker.format.set(0);
	auto make = [&](const fs::path &to) {
		maker.output.set(to.string());
		if (!maker.run("make", {}, error)) return false;
		return d.until([&] { return !maker.running.get(); }, 60);
	};
	CHECK(make(dir / "one.zip") && maker.result.get().rfind("Written: " + (dir / "one.zip").string() + "\nSHA1 ", 0) == 0);
	const std::string first = maker.sha1.get();
	char sha[41] = {};
	uint64_t length = 0;
	CHECK(first.size() == 40 && ce_sha1_file((dir / "one.zip").string().c_str(), sha, &length) == 1 && first == sha);
	CHECK(maker.progress.get() == 1.0);
	/* the files' times are not part of it */
	fs::last_write_time(game / "readme.txt", fs::file_time_type::clock::now() - std::chrono::hours(48));
	CHECK(make(dir / "two.zip") && maker.sha1.get() == first);
	/* a disc: no core's recipe for this folder; one once it has the file the recipe looks for */
	maker.format.set(1);
	CHECK(maker.recognised.get().empty());
	{
		std::ofstream(game / "BOOT.BIN") << "boot";
	}
	maker.run("setFolder", {game.string()}, error);
	CHECK(maker.recognised.get() == "This folder is a test disc: the image is written the way Synth reads it.");
	CHECK(make(dir / "disc.iso") && maker.result.get().rfind("Written: ", 0) == 0 && maker.sha1.get().size() == 40);
	/* the size as Chimera's writes it, its thousands marked */
	CHECK(std::regex_search(maker.result.get(), std::regex(R"(  \([0-9]{1,3}(,[0-9]{3})+ bytes\)$)")));
	/* the recipe's own bytes: the same folder packed with no core's recipe differs */
	{
		MediaMakerViewModel plain(d, {});
		plain.run("setFolder", {game.string()}, error);
		plain.format.set(1);
		plain.output.set((dir / "plain.iso").string());
		CHECK(plain.recognised.get().empty() && plain.run("make", {}, error).has_value());
		CHECK(d.until([&] { return !plain.running.get(); }, 60) && plain.sha1.get().size() == 40 && plain.sha1.get() != maker.sha1.get());
	}
	/* a file inside the folder is refused as soon as Make is pressed, and nothing is written (issue 633) */
	maker.format.set(0);
	CHECK(make(game / "image.zip") && maker.result.get().find("lies inside the folder being packed") != std::string::npos &&
		maker.sha1.get().empty() && !fs::exists(game / "image.zip"));
	/* a zip is not what the recipe writes */
	CHECK(maker.recognised.get().empty());
	/* no file that looks like an earlier image, a .bin among them: no question (issue 637) */
	maker.run("setFolder", {game.string()}, error);
	{
		std::ofstream(game / "extra.bin") << "bin";
	}
	CHECK(make(dir / "plain.zip") && maker.packQuestion.get().empty() && fs::exists(dir / "plain.zip"));
	/* an .iso in the folder: Make asks, naming it, and writes nothing */
	{
		std::ofstream(game / "data" / "Earlier.iso") << "old image";
	}
	const fs::path asked = dir / "asked.zip";
	maker.output.set(asked.string());
	CHECK(maker.run("make", {}, error).has_value());
	CHECK(d.until([&] { return !maker.running.get(); }, 60));
	CHECK(maker.packQuestion.get().find("look like a packed game:\n\ndata/Earlier.iso\n\nThey will be packed inside the new file. Pack anyway?") != std::string::npos);
	CHECK(!fs::exists(asked) && maker.result.get().empty());
	/* Cancel: the question goes, nothing is written */
	CHECK(maker.run("answerPack", {Value(false)}, error).has_value() && maker.packQuestion.get().empty());
	CHECK(d.until([&] { return !maker.running.get(); }, 5) && !fs::exists(asked));
	CHECK(!maker.run("answerPack", {Value(true)}, error));
	/* Pack anyway: everything is packed, the old image too */
	CHECK(maker.run("make", {}, error).has_value() && d.until([&] { return !maker.packQuestion.get().empty(); }, 60));
	CHECK(maker.run("answerPack", {Value(true)}, error).has_value() && maker.packQuestion.get().empty());
	CHECK(d.until([&] { return !maker.running.get() && !maker.sha1.get().empty(); }, 60) && fs::exists(asked));
	{
		std::ifstream in(asked, std::ios::binary);
		const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		CHECK(bytes.find("data/Earlier.iso") != std::string::npos);
	}
	/* more than five: the first five and how many more; a new folder drops the question */
	for (int i = 0; i < 8; i++) std::ofstream(game / ("old" + std::to_string(i) + ".zip")) << "z";
	CHECK(maker.run("make", {}, error).has_value() && d.until([&] { return !maker.packQuestion.get().empty(); }, 60));
	CHECK(maker.packQuestion.get().find("\nand 4 more\n") != std::string::npos);
	maker.run("setFolder", {game.string()}, error);
	CHECK(maker.packQuestion.get().empty());
	CHECK(!maker.run("setFolder", {}, error));
	removeTree(dir);
	return true;
}

/* Chimera's Help menu: the build and the core in a bug report's words, a
 * report's first lines filled in from the session, and a zip of it all */
bool helpMenu(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-help-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	SettingsViewModel settings(d, session);
	HelpViewModel help(d, session, settings);
	std::string error, text;
	/* named as Chimera names a build: its commit and that commit's time on the European clock */
	CHECK(std::regex_match(help.buildName.get(), std::regex(R"(Commit [0-9a-f]{9} \(\d{4}-\d{2}-\d{2} \d{2}:\d{2} CES?T\))")));
	CHECK(help.commit.get().size() == 9 && help.buildName.get().find(help.commit.get()) == 7 &&
		help.commitUrl.get().rfind("https://github.com/ToolAssisted-run/chimera/commit/" + help.commit.get(), 0) == 0);
	/* nothing open: the build alone, and the report says what was not running */
	CHECK(fromValue(help.run("versionReport", {}, error).value_or(Value()), text) && text == "**Chimera build:** " + help.buildName.get());
	/* in another language the About box's name is that language's, and a
	 * report's is still the form's English (owner, 2026-10-31) */
	{
		CHECK(ce_language_use("ru") != 0);
		HelpViewModel russian(d, session, settings);
		ce_language_use("en");
		CHECK(russian.buildName.get().rfind("Commit ", 0) != 0);
		CHECK(fromValue(russian.run("versionReport", {}, error).value_or(Value()), text) && text == "**Chimera build:** " + help.buildName.get());
		CHECK(fromValue(russian.run("makeReport", {}, error).value_or(Value()), text) &&
			text.rfind("**Chimera build:** " + help.buildName.get() + "\n", 0) == 0);
	}
	CHECK(fromValue(help.run("makeReport", {}, error).value_or(Value()), text));
	CHECK(text.find("**Core and version:** <!-- no core was running -->") != std::string::npos &&
		text.find("**System:** <!-- no core was running -->") != std::string::npos &&
		text.find("**Game:** <!-- no project was open -->") != std::string::npos &&
		text.find("**Renderer and non-default settings:** <!-- no core was running -->") != std::string::npos &&
		text.find("**OS and GPU:** <!-- type your operating system here -->, <!-- type your graphics card here -->") != std::string::npos);
	CHECK(text.find("**CPU and memory:** ") != std::string::npos && text.find(" threads)") != std::string::npos &&
		text.find(" GB of memory") != std::string::npos);
	/* the card unnamed when the window drew: asked again as the report is
	 * made, and kept (issue 516) */
	{
		int asked = 0;
		help.gpuNow = [&asked] { asked++; return std::string("Test Card 9000"); };
		CHECK(fromValue(help.run("makeReport", {}, error).value_or(Value()), text) &&
			text.find("**OS and GPU:** <!-- type your operating system here -->, Test Card 9000") != std::string::npos &&
			help.windowGpu.get() == "Test Card 9000" && asked == 1);
		help.run("makeReport", {}, error);
		CHECK(asked == 1);
		help.gpuNow = nullptr;
		help.windowGpu.set("");
	}
	/* nothing to attach: said, as Chimera's window says it */
	if (help.reportFiles.get().empty())
		CHECK(help.status.get() == "No saved project, crash note or log was found. The zip will hold the text.");
	/* the newest crash note goes with a report, its dump beside it; an older one does not */
	{
		const fs::path crashes = dir / "Crashes";
		fs::create_directories(crashes);
		for (const char *stem : {"2026-10-26 10.00.00 pid1", "2026-10-27 10.00.00 pid2"})
		{
			std::ofstream(crashes / (std::string(stem) + ".txt")) << "Chimera crash note\nprocess=1\nkind=access violation\n";
			std::ofstream(crashes / (std::string(stem) + ".dmp")) << "MDMP";
		}
		help.crashFolder.set(crashes.string());
		CHECK(fromValue(help.run("makeReport", {}, error).value_or(Value()), text));
		const std::string files = help.reportFiles.get();
		CHECK(files.find("2026-10-27 10.00.00 pid2.txt") != std::string::npos && files.find("2026-10-27 10.00.00 pid2.dmp") != std::string::npos &&
			files.find("pid1") == std::string::npos);
		/* a report saved between the two: the newer note still goes; saved after both, neither does (issue 659) */
		help.lastReport.set("2026-10-26 12:00:00");
		CHECK(fromValue(help.run("makeReport", {}, error).value_or(Value()), text));
		CHECK(help.reportFiles.get().find("pid2.txt") != std::string::npos && help.reportFiles.get().find("pid1") == std::string::npos);
		help.lastReport.set("2026-10-27 10:00:00");
		CHECK(fromValue(help.run("makeReport", {}, error).value_or(Value()), text));
		CHECK(help.reportFiles.get().find("pid") == std::string::npos);
		help.lastReport.set("");
		help.crashFolder.set("");
	}
	/* which note a report takes: the newest not reported yet, of the project open when one is (issue 659) */
	{
		auto note = [](const std::string &time, const std::string &project) {
			crash::Note n;
			std::string text = "Chimera crash note\ntime=" + time + "\nprocess=7\n";
			if (!project.empty()) text += "session:\n  project=" + project + "\n  system=X\n";
			CHECK(crash::parse(text, "/notes/" + time + ".txt", n));
			return n;
		};
		const std::vector<crash::Note> notes{note("2026-11-20 10:00:00", "G:/runs/one.chimeraProject"),
			note("2026-11-13 23:10:20", "G:/runs/two.chimeraProject"), note("2026-11-01 08:00:00", "")};
		CHECK(HelpViewModel::noteTime(notes[0]) == "2026-11-20 10:00:00");
		CHECK(HelpViewModel::noteProject(notes[1]) == "G:/runs/two.chimeraProject" && HelpViewModel::noteProject(notes[2]).empty());
		/* no project open, never reported: the newest */
		CHECK(HelpViewModel::reportableNote(notes, "", false, "") == 0);
		/* a project open: the newest of that project, another project's passed over */
		CHECK(HelpViewModel::reportableNote(notes, "", true, "G:/runs/two.chimeraProject") == 1);
		CHECK(HelpViewModel::reportableNote(notes, "", true, "G:/runs/three.chimeraProject") == -1);
		/* that project's note was reported already (a report saved after it) */
		CHECK(HelpViewModel::reportableNote(notes, "2026-11-14 00:00:00", true, "G:/runs/two.chimeraProject") == -1);
		CHECK(HelpViewModel::reportableNote(notes, "2026-11-14 00:00:00", false, "") == 0);
		CHECK(HelpViewModel::reportableNote(notes, "2026-11-21 00:00:00", false, "") == -1);
		/* a note's time from its file name when it has no time= line */
		crash::Note named;
		CHECK(crash::parse("Chimera crash note\nprocess=1\n", "/notes/2026-11-13 23.10.20 pid63956.txt", named));
		CHECK(HelpViewModel::noteTime(named) == "2026-11-13 23:10:20");
	}
	/* the sandbox's log where MINIBOX_LOG names it, as a Mac's window names
	 * it in the data folder: that one goes with a report */
	{
		const fs::path log = dir / "named-diag.log";
		std::ofstream(log) << "miniBox: the guest died\n";
#ifdef _WIN32
		_putenv_s("MINIBOX_LOG", log.string().c_str());
#else
		setenv("MINIBOX_LOG", log.string().c_str(), 1);
#endif
		CHECK(fromValue(help.run("makeReport", {}, error).value_or(Value()), text));
		CHECK(help.reportFiles.get().find(log.string()) != std::string::npos);
#ifdef _WIN32
		_putenv_s("MINIBOX_LOG", "");
#else
		unsetenv("MINIBOX_LOG");
#endif
		std::error_code ec;
		fs::remove(log, ec);
	}
	/* a project open: its core, its game, its settings off their defaults */
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get() && settings.shown.get() > 0; }, 60));
	const fs::path project = dir / "walker.chimeraProject";
	CHECK(session.run("saveProject", {project.string()}, error).has_value());
	/* the path is said a moment before the project is: both, before the report */
	CHECK(d.until([&] { return session.projectPath.get() == project.string() && session.hasProject.get(); }, 20));
	CHECK(fromValue(help.run("versionReport", {}, error).value_or(Value()), text) &&
		text.rfind("**Chimera build:** " + help.buildName.get() + "\n**Core and version:** Synth ", 0) == 0);
	/* with the system the core runs and its renderer, always (issue 698): the
	 * package's name for its system and the id; the synthetic core has no renderer setting */
	CHECK(text.find("\n**System:** Synthetic Witness (Synth)\n**Renderer:** none (the core has no renderer setting)") != std::string::npos);
	CHECK(settings.run("set", {std::string("initFillByte"), int64_t{7}}, error).has_value());
	help.osName.set("Some System (x86_64)");
	/* the card the window draws on, when no core drew on one (issue 427) */
	help.windowGpu.set("Some Card 1060");
	CHECK(fromValue(help.run("makeReport", {}, error).value_or(Value()), text));
	CHECK(text.find("**OS and GPU:** Some System (x86_64), Some Card 1060\n") != std::string::npos);
	{
		issue_report::Facts gl;
		gl.os = "Some System (x86_64)";
		gl.glRenderer = "GeForce GTX 1060/PCIe/SSE2";
		gl.glVersion = "4.6.0 NVIDIA 581.57";
		gl.windowGpu = "Some Card 1060";
		CHECK(issue_report::firstLines(gl).find("**OS and GPU:** Some System (x86_64), GeForce GTX 1060/PCIe/SSE2, OpenGL 4.6.0 NVIDIA 581.57\n") !=
			std::string::npos);
	}
	std::printf("report:\n%s\n", text.c_str());
	CHECK(text.find("**Game:** rom: walker.testrom") != std::string::npos);
	CHECK(text.find("\n\n**System:** Synthetic Witness (Synth)\n\n") != std::string::npos);
	CHECK(text.find("**Renderer and non-default settings:**\n- Renderer: none (the core has no renderer setting)\n- Initial RAM Fill: 7 (default: 0)") !=
		std::string::npos);
	/* a renderer setting is said at its default too, and once (issue 698) */
	{
		issue_report::Facts r;
		r.coreRunning = true;
		r.system = issue_report::systemText("Xbox 360", "X360");
		r.renderer = issue_report::Setting{"Renderer", "vulkan-hw", "vulkan-hw"};
		const std::string lines = issue_report::firstLines(r);
		CHECK(lines.find("**System:** Xbox 360 (X360)") != std::string::npos &&
			lines.find("**Renderer and non-default settings:**\n- Renderer: vulkan-hw (the default)\n- every other setting is at its default") !=
				std::string::npos);
		/* in the form's English, whatever language the core's own label is in */
		r.renderer = issue_report::Setting{"Darstellung", "null", "vulkan-hw"};
		r.changed = {{"Resolution Scale", "2", "1"}};
		CHECK(issue_report::firstLines(r).find("\n- Renderer: null (default: vulkan-hw)\n- Resolution Scale: 2 (default: 1)") != std::string::npos);
		CHECK(issue_report::versionLines("Commit 1", "Xenia", "Xbox 360 (X360)", r.renderer) ==
			"**Chimera build:** Commit 1\n**Core and version:** Xenia\n**System:** Xbox 360 (X360)\n**Renderer:** null (default: vulkan-hw)");
		CHECK(issue_report::systemText("GB", "GB") == "GB" && issue_report::systemText("", "GB") == "GB");
	}
	CHECK(text.find("**OS and GPU:** Some System (x86_64), ") != std::string::npos);
	CHECK(help.reportFiles.get().rfind(project.string(), 0) == 0);
	/* in one zip: the report, the picture given, the files */
	const fs::path picture = dir / "shot.png";
	{
		std::ofstream out(picture, std::ios::binary);
		out << "\x89PNG not really";
	}
	const fs::path zip = dir / "report.zip";
	/* the entries of a zip, and one's text */
	auto entries = [](const fs::path &path) {
		std::map<std::string, std::string> out;
		mz_zip_archive z{};
		if (!mz_zip_reader_init_file(&z, path.string().c_str(), 0)) return out;
		for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z); i++)
		{
			char name[512];
			mz_zip_reader_get_filename(&z, i, name, sizeof name);
			size_t size = 0;
			void *data = mz_zip_reader_extract_to_heap(&z, i, &size, 0);
			out[name] = data != nullptr ? std::string(static_cast<const char *>(data), size) : std::string();
			mz_free(data);
		}
		mz_zip_reader_end(&z);
		return out;
	};
	help.lastReport.set("");
	CHECK(help.run("saveReport", {zip.string(), picture.string()}, error).has_value());
	/* a saved report says when, so the crash notes it could carry are not attached again */
	CHECK(help.lastReport.get().size() == 19);
	{
		const auto in = entries(zip);
		CHECK(in.count("report.md") == 1 && in.at("report.md") == text + "\n" && in.count("game.png") == 1 && in.at("game.png") == "\x89PNG not really");
		CHECK(in.count("walker.chimeraProject") == 1 && in.at("walker.chimeraProject") == readFile(project));
	}
	/* as Chimera says it: the name and the size */
	CHECK(std::regex_match(help.status.get(), std::regex(R"(Saved report\.zip \([0-9]+\.[0-9] MB\)\.)")));
	/* the text and the files deflated, as Chimera's; the picture stored */
	{
		mz_zip_archive z{};
		CHECK(mz_zip_reader_init_file(&z, zip.string().c_str(), 0));
		auto method = [&](const char *name) {
			const int i = mz_zip_reader_locate_file(&z, name, nullptr, 0);
			mz_zip_archive_file_stat st{};
			return i >= 0 && mz_zip_reader_file_stat(&z, static_cast<mz_uint>(i), &st) ? static_cast<int>(st.m_method) : -1;
		};
		CHECK(method("report.md") == MZ_DEFLATED && method("walker.chimeraProject") == MZ_DEFLATED && method("game.png") == 0);
		mz_zip_reader_end(&z);
	}
	/* only the files ticked; one that cannot be read said by name */
	{
		const fs::path some = dir / "some.zip";
		const std::string list = help.reportFiles.get();
		help.reportFiles.set(list + "\n" + (dir / "gone.dmp").string());
		CHECK(help.run("saveReport", {some.string(), std::string(), (dir / "gone.dmp").string()}, error).has_value());
		const auto in = entries(some);
		CHECK(in.size() == 1 && in.count("report.md") == 1);
		CHECK(help.status.get().find(" Could not read: gone.dmp.") != std::string::npos);
		help.reportFiles.set(list);
		/* a zip that cannot be written: said, and nothing left behind */
		CHECK(!help.run("saveReport", {(dir / "no such folder" / "x.zip").string(), std::string()}, error) &&
			help.status.get().rfind("The zip was not saved: ", 0) == 0 && error == help.status.get());
	}
	/* Export Core Log: kept from a restart on, listed with a report's files, off with the file kept */
	{
		const fs::path log = dir / "core.log";
		std::string name;
		CHECK(fromValue(session.run("coreLogName", {}, error).value_or(Value()), name) && name.rfind("Synth core log ", 0) == 0 &&
			name.size() > 4 && name.compare(name.size() - 4, 4, ".txt") == 0);
		CHECK(session.run("startCoreLog", {log.string()}, error).has_value() && session.coreLogPath.get() == log.string());
		const int64_t opened = session.opens.get();
		session.run("restart", {}, error);
		CHECK(d.until([&] { return session.opens.get() > opened && session.isOpen.get(); }, 60));
		int64_t size = 0;
		CHECK(fromValue(session.run("coreLogSize", {}, error).value_or(Value()), size) && size > 0);
		CHECK(readFile(log).find("session: core package") != std::string::npos);
		help.run("makeReport", {}, error);
		CHECK(help.reportFiles.get().find(log.string()) != std::string::npos);
		CHECK(session.run("stopCoreLog", {}, error).has_value() && session.coreLogPath.get().empty());
		CHECK(std::string(ce_core_log_path()).empty() && fs::exists(log));
		CHECK(session.status.get() == "The core log is off. It is in " + log.string() + ": attach that file to your issue.");
		CHECK(!session.run("startCoreLog", {(dir / "no such folder" / "x.log").string()}, error) &&
			error.rfind("The core log could not be started: ", 0) == 0);
	}
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* Chimera's Emulator menu (Game for a game core) and what it offers for the
 * core open: a game's own timer over the picture (the save data written out
 * is the core's own window now, issue 610) */
bool coreMenu(const char *package, const char *rom, const char *slotsPackage, const char *gamePackage)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-coremenu-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	CHECK(session.hasGameTimer.get() && !session.isGameCore.get());
	/* the game's own timer, when shown */
	CHECK(session.gameTimeText.get().empty());
	session.showGameTime.set(true);
	session.key("Down", true);
	for (int i = 0; i < 20; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 20; }, 20));
	session.key("Down", false);
	d.until([] { return false; }, 0.2);
	std::printf("game time: %s\n", session.gameTimeText.get().c_str());
	CHECK(std::regex_match(session.gameTimeText.get(), std::regex("IGT \\d\\d:\\d\\d\\.\\d\\d\\d")));
	session.showGameTime.set(false);
	/* Display Real Time: each frame as long as the core's rate said after it
	 * ran, 1/60 s here, added up to the current frame (owner, 2026-10-31) */
	CHECK(session.realTimeText.get().empty());
	session.showRealTime.set(true);
	CHECK(session.realTimeText.get() == "RTA 00:00.333");
	CHECK(inputs.lengthAt(0) == 16'666'666'667 && inputs.lengthAt(19) == 16'666'666'667 && inputs.lengthAt(20) == 0);
	session.run("seek", {int64_t{6}}, error);
	CHECK(d.until([&] { return session.frame.get() == 6; }, 20));
	CHECK(session.realTimeText.get() == "RTA 00:00.100");
	/* frames run by a seek, which draws none, have their lengths too */
	session.run("seek", {int64_t{120}}, error);
	CHECK(d.until([&] { return session.frame.get() == 120; }, 30));
	CHECK(session.realTimeText.get() == "RTA 00:02.000" && inputs.lengthAt(119) == 16'666'666'667);
	/* frames of another length, as a machine's video mode gives them: five at 1/70 s */
	session.run("seek", {int64_t{6}}, error);
	CHECK(d.until([&] { return session.frame.get() == 6; }, 20));
	session.showRealTime.set(false);
	for (int64_t f = 0; f < 5; f++) inputs.setLength(f, 14'285'714'286);
	session.showRealTime.set(true);
	CHECK(session.realTimeText.get() == "RTA 00:00.088");
	/* from an hour on, the hours */
	CHECK(SessionViewModel::realTime(62'345) == "01:02.345" && SessionViewModel::realTime(3'723'456) == "1:02:03.456" &&
		SessionViewModel::realTime(0) == "00:00.000");
	/* frames put in and taken out move the lengths after them */
	inputs.setLength(2, 7);
	inputs.insert(1, 2);
	CHECK(inputs.lengthAt(1) == 0 && inputs.lengthAt(2) == 0 && inputs.lengthAt(4) == 7);
	inputs.remove(1, 2);
	CHECK(inputs.lengthAt(2) == 7);
	session.showRealTime.set(false);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* another emulator; a game core */
	openGame(session, slotsPackage, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	CHECK(!session.isGameCore.get());
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	openGame(session, gamePackage, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60) && session.isGameCore.get());
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* The roll leaves out the columns of a player with nothing bound (issue 622): not hidden, not there; binding the
 * player brings them back; a player the movie has input for keeps its columns; the movie itself keeps every control */
bool unboundPlayers(const char *package, const char *rom)
{
	/* the rule alone: a key on a control of a device that is not plugged in (a core's IsButtonActive and
	 * IsAxisActive say so) does not make its player bound, as Mesen binds player 2's Zapper and Power Pad
	 * by default (issue 622) */
	{
		using Axis = SessionViewModel::Axis;
		const std::vector<int32_t> players{0, 1, 1, 2, 2};
		const std::vector<std::string> texts{"Enter", "Z", "", "", "WMouse L"};
		Axis x;
		x.name = "P2 Zapper X";
		x.player = 2;
		std::vector<AnalogBind> analog(1);
		CHECK((SessionViewModel::unboundPlayersOf(players, {}, texts, {}, {}) == std::set<int32_t>{}));
		CHECK((SessionViewModel::unboundPlayersOf(players, {true, true, true, true, false}, texts, {}, {}) == std::set<int32_t>{2}));
		analog[0].value = "WMouse X";
		x.active = true;
		CHECK((SessionViewModel::unboundPlayersOf(players, {true, true, true, true, false}, texts, {x}, analog) == std::set<int32_t>{}));
		x.active = false;
		CHECK((SessionViewModel::unboundPlayersOf(players, {true, true, true, true, false}, texts, {x}, analog) == std::set<int32_t>{2}));
		CHECK((SessionViewModel::unboundPlayersOf(players, {true, false, true, true, false}, texts, {x}, analog) == std::set<int32_t>{1, 2}));
	}
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get() && roll.frames().columnCount() == 47; }, 60));
	const std::vector<std::string> names = session.buttonNames();
	auto columnOf = [&](const std::string &name) {
		for (int32_t c = 0; c < roll.frames().columnCount(); c++)
			if (roll.frames().columnName(c) == name) return c;
		return -1;
	};
	/* the second player's buttons, and the first's */
	std::vector<size_t> second, first;
	for (size_t b = 0; b < names.size(); b++)
	{
		if (session.playerOf(names[b]) == 2) second.push_back(b);
		if (session.playerOf(names[b]) == 1) first.push_back(b);
	}
	CHECK(!second.empty() && !first.empty());
	if (second.empty() || first.empty()) return false;
	const std::string p1 = names[first[0]], p2 = names[second[0]];
	const int32_t c1 = columnOf(p1), c2 = columnOf(p2);
	auto groupNames = [&] {
		std::vector<std::string> out;
		for (const auto &r : roll.rowLists())
			if (r.name == "columnGroups")
				for (int64_t i = 0; i < r.model->rowCount(); i++)
				{
					std::string t;
					fromValue(r.model->cell(i, 0), t);
					out.push_back(t);
				}
		return out;
	};
	auto has = [](const std::vector<std::string> &v, const std::string &x) { return std::find(v.begin(), v.end(), x) != v.end(); };
	auto bindEverything = [&](bool player1, bool player2, const std::string &key = std::string()) {
		std::vector<std::string> texts = session.bindingTexts();
		texts.resize(names.size());
		for (size_t b = 0; b < names.size(); b++)
		{
			const int32_t p = session.playerOf(names[b]);
			if (p == 1) texts[b] = player1 ? (texts[b].empty() ? "F1" : texts[b]) : "";
			if (p == 2) texts[b] = player2 ? (key.empty() ? "F2" : (b == second[0] ? key : texts[b])) : "";
		}
		session.setBindingTexts(texts);
		std::vector<AnalogBind> binds = session.analogBinds();
		binds.resize(session.axes().size());
		for (size_t a = 0; a < binds.size(); a++)
			if (session.axes()[a].player >= 1 && !(session.axes()[a].player == 1 ? player1 : player2)) binds[a] = AnalogBind();
		session.setAnalogBinds(binds);
	};
	/* the first player bound, the second not: the second's columns are not in the roll, and not hidden by the person either */
	bindEverything(true, false);
	CHECK(roll.frames().columnHidden(c2) && !roll.frames().columnHidden(c1));
	CHECK(roll.unboundColumns.get().find(p2) != std::string::npos && roll.unboundColumns.get().find(p1) == std::string::npos);
	CHECK(roll.hiddenColumns.get().find(p2) == std::string::npos);
	CHECK(!has(groupNames(), "Player 2") && has(groupNames(), "Player 1"));
	/* the console's controls (player 0) are never left out */
	for (int32_t c = 0; c < roll.frames().columnCount(); c++)
		if (session.playerOf(roll.frames().columnName(c)) == 0) CHECK(roll.unboundColumns.get().find(roll.frames().columnName(c)) == std::string::npos);
	/* the movie keeps every control: the same columns, in the same order */
	CHECK(roll.frames().columnCount() == 47 && columnOf(p2) == c2);
	/* what the person hid stays hidden whatever is bound */
	CHECK(roll.run("hideColumn", {p1}, error).has_value() && roll.hiddenColumns.get().find(p1) != std::string::npos);
	roll.run("showColumn", {p1}, error);
	/* binding a button of the player brings every column of it back */
	bindEverything(true, true);
	CHECK(roll.unboundColumns.get().empty() && !roll.frames().columnHidden(c2) && has(groupNames(), "Player 2"));
	/* nothing bound at all: no player has columns (owner, 2026-11-20: no exception) */
	bindEverything(false, false);
	CHECK(roll.frames().columnHidden(c2) && roll.frames().columnHidden(c1));
	CHECK(roll.unboundColumns.get().find(p1) != std::string::npos && roll.unboundColumns.get().find(p2) != std::string::npos);
	/* a player the movie has input for has no columns either once nothing is bound to it; the input stays in the movie */
	bindEverything(true, true, "F9");
	session.recordingMode.set(true);
	session.key("F9", true);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 1; }, 10));
	session.key("F9", false);
	CHECK(inputs.size() == 1 && inputs.at(0).test(second[0]));
	bindEverything(true, false);
	CHECK(roll.unboundColumns.get().find(p2) != std::string::npos && roll.frames().columnHidden(c2));
	CHECK(inputs.size() == 1 && inputs.at(0).test(second[0]));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

/* The piano roll's Columns menu as Chimera's: the console's columns at the
 * top, a group a player, the keyboard keys thirty a group (hidden until
 * shown, as Chimera's piano roll has them); a group shown or hidden at once */
bool columnsMenu(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	openGame(session, package, std::string(rom), error);
	/* the columns, and then the ones hidden at first, which come a moment after */
	CHECK(d.until([&] { return session.isOpen.get() && roll.frames().columnCount() == 47 && !roll.hiddenColumns.get().empty(); }, 60));
	/* every player has a key bound: a player with none has no columns (issue 622, tested in unboundPlayers) */
	{
		std::vector<std::string> texts = session.bindingTexts();
		texts.resize(session.buttonNames().size());
		for (size_t b = 0; b < texts.size(); b++)
			if (session.playerOf(session.buttonNames()[b]) > 0 && texts[b].empty()) texts[b] = "F1";
		session.setBindingTexts(texts);
	}
	RowModel *groups = nullptr, *columns = nullptr;
	for (const auto &r : roll.rowLists())
	{
		if (r.name == "columnGroups") groups = r.model;
		if (r.name == "columns") columns = r.model;
	}
	CHECK(groups != nullptr && columns != nullptr);
	if (groups == nullptr || columns == nullptr) return false;
	auto text = [](RowModel *m, int64_t row, int32_t col) {
		std::string t;
		fromValue(m->cell(row, col), t);
		return t;
	};
	auto flag = [](RowModel *m, int64_t row, int32_t col) {
		bool b = false;
		fromValue(m->cell(row, col), b);
		return b;
	};
	auto columnRow = [&](const std::string &name) {
		for (int64_t i = 0; i < columns->rowCount(); i++)
			if (text(columns, i, 0) == name) return i;
		return int64_t{-1};
	};
	CHECK(groups->rowCount() == 4);
	CHECK(text(groups, 0, 0) == "Keys (A - 3)" && text(groups, 1, 0) == "Keys (4 - 9)" && text(groups, 2, 0) == "Player 1" &&
		text(groups, 3, 0) == "Player 2");
	CHECK(text(groups, 0, 1) == "Keys" && text(groups, 1, 1) == "Keys" && text(groups, 3, 1) == "Player 2");
	CHECK(text(columns, columnRow("P1 Up"), 4) == "Player 1" && text(columns, columnRow("Power"), 4).empty() &&
		text(columns, columnRow("Key A"), 4) == "Keys (A - 3)" && text(columns, columnRow("Key 9"), 4) == "Keys (4 - 9)");
	/* the keys and Power hidden at first, as Chimera's piano roll hides them */
	CHECK(!flag(groups, 0, 2) && flag(groups, 2, 2) && !flag(columns, columnRow("Power"), 2));
	CHECK(roll.run("showGroup", {std::string("Keys"), true}, error).has_value() && flag(groups, 0, 2) && flag(groups, 1, 2));
	CHECK(flag(columns, columnRow("Key 5"), 2));
	CHECK(roll.run("showGroup", {std::string("Player 2"), false}, error).has_value() && !flag(groups, 3, 2) &&
		!flag(columns, columnRow("P2 B"), 2) && flag(columns, columnRow("P1 A"), 2));
	CHECK(!roll.run("showGroup", {std::string("Player 7"), true}, error) && error == "no group Player 7");
	/* input rolls, as Chimera's TAStudio has them: a new one shows the columns hidden in any roll, put where
	 * the one used was (which moves along one); each keeps its own columns; the one used is the menus' */
	{
		const RowModel &frames = roll.frames();
		auto hiddenIn = [&](int64_t view, const std::string &name) {
			for (int32_t c = 0; c < frames.columnCount(); c++)
				if (frames.columnName(c) == name) return frames.columnHiddenIn(view, c);
			return false;
		};
		CHECK(roll.rollCount.get() == 1 && roll.activeRoll.get() == 0);
		CHECK(roll.run("newRoll", {}, error) == Value(int64_t{0}) && roll.rollCount.get() == 2 && roll.activeRoll.get() == 1);
		/* Player 2 and Power were hidden: the new one shows them alone */
		CHECK(!hiddenIn(0, "P2 B") && !hiddenIn(0, "Power") && hiddenIn(0, "P1 A") && hiddenIn(0, "Key A"));
		CHECK(hiddenIn(1, "P2 B") && !hiddenIn(1, "P1 A") && !hiddenIn(1, "Key A"));
		/* the new one used: its columns in the menus, its own to hide */
		CHECK(roll.run("setActiveRoll", {int64_t{0}}, error).has_value() && flag(columns, columnRow("P2 B"), 2) &&
			!flag(columns, columnRow("P1 A"), 2));
		CHECK(roll.run("hideColumn", {std::string("P2 B")}, error).has_value() && hiddenIn(0, "P2 B") && !hiddenIn(1, "P1 A"));
		CHECK(!roll.run("setActiveRoll", {int64_t{2}}, error) && error == "no input roll 2");
		/* taken away: the other is the one used */
		CHECK(roll.run("deleteRoll", {}, error).has_value() && roll.rollCount.get() == 1 && roll.activeRoll.get() == 0);
		CHECK(hiddenIn(0, "P2 B") && !hiddenIn(0, "P1 A") && !hiddenIn(0, "Key A") && flag(columns, columnRow("P1 A"), 2));
		CHECK(roll.run("deleteRoll", {}, error).has_value() && roll.rollCount.get() == 1);
	}
	/* Config > Controllers chooses TAStudio's columns (issue 391): a box a control, in the window's copy
	 * until Save; a tab's at once; Cancel lets them go */
	{
		ControlsViewModel controls(d, session, &roll);
		RowModel *buttons = nullptr;
		for (const auto &r : controls.rowLists())
			if (r.name == "buttons") buttons = r.model;
		CHECK(buttons != nullptr && buttons->columnName(6) == "column");
		if (buttons == nullptr) return false;
		/* the package declares its players, Power player 2's whatever its name says: the
		 * session, the roll's columns and the Controllers window's tabs go by it */
		CHECK(session.playerOf("Power") == 2 && session.playerOf("P1 Up") == 1 && session.playerOf("P2 B") == 2 &&
			session.playerOf("Key A") == 0);
		{
			const RowModel &frames = roll.frames();
			int32_t power = -1;
			for (int32_t c = 0; c < frames.columnCount(); c++)
				if (frames.columnName(c) == "Power") power = c;
			CHECK(power >= 0 && frames.columnPlayer(power) == 2 && frames.columnPlayer(0) == 1);
		}
		CHECK(controls.groupOf("Power") == "Player 2" && controls.groupOf("Key A") == "Console");
		auto buttonRow = [&](const std::string &name) {
			for (int64_t i = 0; i < buttons->rowCount(); i++)
				if (text(buttons, i, 0) == name) return i;
			return int64_t{-1};
		};
		CHECK(!flag(buttons, buttonRow("P2 B"), 6) && flag(buttons, buttonRow("P1 A"), 6));
		/* the window opened and closed, a column changed in TAStudio: the rows change in place, not made
		 * again, which made every box of the window again (over a second for a Nintendo 64, issues 438, 443) */
		{
			int resets = 0, changes = 0;
			auto resetWatch = buttons->reset.connect([&] { resets++; });
			auto changeWatch = buttons->changed.connect([&](int64_t first, int64_t last) {
				changes += first == 0 && last == buttons->rowCount() - 1;
			});
			controls.run("edit", {}, error);
			controls.run("cancel", {}, error);
			roll.run("hideColumn", {std::string("P1 A")}, error);
			roll.run("showColumn", {std::string("P1 A")}, error);
			CHECK(resets == 0 && changes >= 4);
		}
		CHECK(controls.run("edit", {}, error).has_value() && controls.columnsRoll.get() == 0);
		CHECK(controls.run("showColumn", {std::string("P1 A"), false}, error).has_value());
		CHECK(controls.run("showColumns", {std::string("buttons"), std::string("Player 2"), true}, error).has_value());
		/* the copy changed, TAStudio not yet */
		CHECK(!flag(buttons, buttonRow("P1 A"), 6) && flag(buttons, buttonRow("P2 B"), 6) && flag(buttons, buttonRow("P2 A"), 6));
		CHECK(flag(columns, columnRow("P1 A"), 2) && !flag(columns, columnRow("P2 B"), 2));
		CHECK(controls.run("cancel", {}, error).has_value());
		CHECK(flag(buttons, buttonRow("P1 A"), 6) && !flag(buttons, buttonRow("P2 B"), 6));
		/* again, and saved */
		controls.run("edit", {}, error);
		controls.run("showColumn", {std::string("P1 A"), false}, error);
		controls.run("showColumns", {std::string("buttons"), std::string("Player 2"), true}, error);
		CHECK(controls.run("save", {}, error).has_value() && error.empty());
		CHECK(!flag(columns, columnRow("P1 A"), 2) && flag(columns, columnRow("P2 B"), 2) && flag(columns, columnRow("P2 A"), 2));
		CHECK(!flag(buttons, buttonRow("P1 A"), 6) && flag(buttons, buttonRow("P2 B"), 6));
		/* hidden in TAStudio, shown here */
		CHECK(roll.run("hideColumn", {std::string("P2 B")}, error).has_value() && !flag(buttons, buttonRow("P2 B"), 6));
		CHECK(!controls.run("showColumn", {std::string("P9 Z"), true}, error) && error == "no control P9 Z");
		CHECK(!controls.run("showColumns", {std::string("keys"), std::string(), true}, error) &&
			error == "no kind keys: buttons or analog");
		/* with several input rolls, the window says which it chooses for */
		roll.run("newRoll", {}, error);
		CHECK(controls.run("edit", {}, error).has_value() && controls.columnsRoll.get() == 2);
		controls.run("cancel", {}, error);
		roll.run("deleteRoll", {}, error);
	}
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

std::string readFile(const std::filesystem::path &p);

bool machine(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;

	openGame(session, package, std::string(rom), error);
	CHECK(error.empty());
	if (!d.until([&] { return session.isOpen.get() || session.status.get().rfind("Could not", 0) == 0; }, 60))
	{
		std::fprintf(stderr, "FAIL: the machine did not open: %s\n", session.status.get().c_str());
		failures++;
		return true;
	}
	CHECK(session.isOpen.get());
	if (!session.isOpen.get()) std::fprintf(stderr, "  the machine did not open: %s\n", session.status.get().c_str());
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	CHECK(session.buttonCount.get() == 8);
	CHECK(roll.rowLists()[0].model->columnCount() == 8);
	CHECK(roll.rowLists()[0].model->columnName(4) == "P1 A");

	/* X is bound to P1 A (button 4): held over one frame advance, it is recorded */
	int64_t changedRows = 0, appendedRows = 0;
	Connection w1 = roll.rowLists()[0].model->changed.connect([&](int64_t a, int64_t b) { changedRows += b - a + 1; });
	Connection w2 = roll.rowLists()[0].model->appended.connect([&](int64_t a, int64_t b) { appendedRows += b - a + 1; });
	session.key("X", true);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 1; }, 10));
	session.key("X", false);
	CHECK(inputs.size() == 1 && inputs.at(0).low() == (uint64_t{1} << 4));
	CHECK(appendedRows == 1);
	CHECK(roll.currentFrame.get() == 1);

	/* a picture came out of it */
	Picture::Frame f;
	CHECK(session.screen.takeIfNewer(0, f) && f.width > 0 && f.height > 0 && f.pixels.size() == size_t(f.width) * f.height);
	/* opaque, whatever the core left in the fourth byte: a desktop that takes
	 * it as see-through showed through the picture (issue 393) */
	CHECK(std::all_of(f.pixels.begin(), f.pixels.end(), [](uint32_t p) { return p >> 24 == 0xFF; }));
	{
		Picture picture;
		const uint32_t left[4] = {0x00102030u, 0x7F405060u, 0xFF708090u, 0x01A0B0C0u};
		picture.publish(left, 2, 2, 2, 2);
		const std::vector<uint32_t> opaque = {0xFF102030u, 0xFF405060u, 0xFF708090u, 0xFFA0B0C0u};
		Picture::Frame shown;
		CHECK(picture.takeIfNewer(0, shown) && shown.pixels == opaque);
		/* the window's: the picture's own pixels, not a copy, its own pixels left alone (issues 568, 776) */
		std::shared_ptr<const std::vector<uint32_t>> kept;
		Picture::Frame window;
		window.pixels = {1};
		CHECK(picture.takeIfNewer(0, window, kept) && kept != nullptr && *kept == opaque && window.width == 2 && window.height == 2);
		CHECK(window.serial == shown.serial && window.pixels == std::vector<uint32_t>{1});
		CHECK(!picture.takeIfNewer(window.serial, window, kept));
	}
	/* and it saves as chimera-run writes one: a TGA, rows bottom-up */
	{
		namespace fs = std::filesystem;
		const fs::path shot = fs::temp_directory_path() / ("chimera-test-shot-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tga");
		CHECK(session.run("savePicture", {shot.string()}, error).has_value());
		const std::string tga = readFile(shot);
		CHECK(tga.size() == 18 + size_t(f.width) * f.height * 4 && tga[2] == 2 && static_cast<uint8_t>(tga[16]) == 32);
		/* every row where a TGA keeps it: the picture's last row first */
		std::string rows;
		for (int32_t y = f.height - 1; y >= 0; y--)
			rows.append(reinterpret_cast<const char *>(&f.pixels[size_t(y) * f.width]), size_t(f.width) * 4);
		CHECK(tga.size() > 18 && tga.compare(18, std::string::npos, rows) == 0);
		fs::remove(shot);
	}

	/* a press on the cell flips it; a drag down the column gives the next cells the same */
	auto held = roll.run("press", {int64_t{0}, int64_t{4}}, error);
	CHECK(held && std::get<bool>(*held) == false && inputs.at(0).low() == 0);
	roll.run("fill", {int64_t{10}}, error);
	roll.run("press", {int64_t{2}, int64_t{7}}, error);
	roll.run("drag", {int64_t{3}, int64_t{7}}, error);
	roll.run("drag", {int64_t{4}, int64_t{7}}, error);
	CHECK(inputs.at(2).low() == (uint64_t{1} << 7) && inputs.at(3).low() == (uint64_t{1} << 7) && inputs.at(4).low() == (uint64_t{1} << 7));
	CHECK(changedRows >= 4);

	/* the press and its drag are one edit: one undo takes them all back,
	 * one redo does them again; an undone fill shortens the inputs again */
	CHECK(roll.canUndo.get() && !roll.canRedo.get());
	roll.run("undo", {}, error);
	CHECK(inputs.at(2).low() == 0 && inputs.at(3).low() == 0 && inputs.at(4).low() == 0);
	CHECK(roll.canRedo.get());
	roll.run("redo", {}, error);
	CHECK(inputs.at(2).low() == (uint64_t{1} << 7) && inputs.at(3).low() == (uint64_t{1} << 7) && inputs.at(4).low() == (uint64_t{1} << 7));
	CHECK(!roll.canRedo.get());
	roll.run("fill", {int64_t{25}}, error);
	CHECK(inputs.size() == 25);
	roll.run("undo", {}, error);
	CHECK(inputs.size() == 10 && roll.frameCount.get() == 10);
	roll.run("redo", {}, error);
	CHECK(inputs.size() == 25);
	roll.run("undo", {}, error);
	/* a new edit after an undo forgets what could be redone */
	roll.run("toggle", {int64_t{5}, int64_t{0}}, error);
	CHECK(!roll.canRedo.get());
	roll.run("undo", {}, error);
	CHECK(inputs.at(5).low() == 0 && inputs.size() == 10);

	/* playing runs at the machine's own rate and plays what the log holds */
	session.run("play", {}, error);
	CHECK(d.until([&] { return session.frame.get() >= 30; }, 10));
	/* and its sound reaches the speakers (OpenAL's null device, in the test) */
	if (session.sound.get() == "Sound on") CHECK(session.soundQueued.get() > 0);
	else std::printf("SKIP the sound check: %s\n", session.sound.get().c_str());
	session.run("pause", {}, error);
	CHECK(d.until([&] { return !session.running.get(); }, 5));
	const int64_t stopped = session.frame.get();
	d.until([] { return false; }, 0.2);
	CHECK(session.frame.get() == stopped);
	CHECK(inputs.at(3).low() == (uint64_t{1} << 7)); /* played, not overwritten */
	CHECK(inputs.size() >= stopped);

	/* seeking: back to a frame and forward again draws the same picture,
	 * and a seek near a stored state runs only the last frame */
	auto pictureNow = [&] {
		Picture::Frame p;
		session.screen.takeIfNewer(0, p);
		return p.pixels;
	};
	auto seek = [&](int64_t f) {
		std::string e;
		session.run("seek", {f}, e);
		const bool there = d.until([&] { return session.frame.get() == f; }, 20);
		d.until([] { return false; }, 0.05); /* let the last report land */
		return there;
	};
	const std::vector<uint32_t> atStop = pictureNow();
	CHECK(session.greenEnd.get() == stopped);
	CHECK(session.greenzoneStates.get() > 0);
	CHECK(seek(10));
	CHECK(session.frame.get() == 10 && session.lastSeekFrames.get() == 1);
	CHECK(session.greenEnd.get() == stopped); /* going back changes no input */
	CHECK(seek(stopped));
	CHECK(pictureNow() == atStop);

	/* an edit before the current frame: the states after it go, the
	 * machine goes back to it and runs on to where it was (autoRestore) */
	session.autoRestore.set(true);
	const auto right = std::find(session.buttonNames().begin(), session.buttonNames().end(), "P1 Right") - session.buttonNames().begin();
	CHECK(right < 8);
	roll.run("paint", {int64_t{5}, int64_t{25}, static_cast<int64_t>(right), true}, error);
	CHECK(d.until([&] { return session.frame.get() == stopped && session.greenEnd.get() == stopped && session.lastSeekFrames.get() > 0; }, 20));
	/* the picture of the replay comes after it: waited for, not slept for, as a slower
	 * machine (macOS under Rosetta 2) has it later than a tenth of a second */
	d.until([&] { return pictureNow() != atStop; }, 5);
	const std::vector<uint32_t> walked = pictureNow();
	CHECK(walked != atStop); /* the walker walked: the edit reached the machine */
	/* and taking the edit back gives the first picture again */
	roll.run("paint", {int64_t{5}, int64_t{25}, static_cast<int64_t>(right), false}, error);
	CHECK(d.until([&] { return session.frame.get() == stopped && session.greenEnd.get() == stopped; }, 20));
	d.until([] { return false; }, 0.1);
	CHECK(pictureNow() == atStop);
	/* without autoRestore the machine stays at the edit */
	session.autoRestore.set(false);
	roll.run("toggle", {int64_t{3}, static_cast<int64_t>(right)}, error);
	CHECK(d.until([&] { return session.frame.get() == 3; }, 20));
	CHECK(session.greenEnd.get() == 3);
	roll.run("toggle", {int64_t{3}, static_cast<int64_t>(right)}, error);
	session.autoRestore.set(true);

	/* The engine honours an edit behind the machine whoever asks next: a
	 * seek forward past it, or one frame - with no piano roll to send the
	 * machine back. What it gives equals a whole replay from frame 0. The
	 * edits span several frames: on some the game reads no input. */
	{
		const int64_t at = session.frame.get();
		std::vector<Buttons> kept(20);
		inputs.read(0, kept);
		auto flip = [&](int64_t first, int64_t last) {
			for (int64_t f = first; f <= last; f++) inputs.set(f, Buttons::first64(inputs.at(f).low() ^ (uint64_t{1} << right))); /* straight into the engine's movie */
		};
		auto replayed = [&](int64_t to) {
			std::string e;
			session.run("seek", {int64_t{0}}, e);
			d.until([&] { return session.frame.get() == 0; }, 20);
			session.run("seek", {to}, e);
			d.until([&] { return session.frame.get() == to; }, 20);
			return session.readDomain("RAM");
		};
		flip(2, 9);
		session.run("seek", {at + 5}, error);
		CHECK(d.until([&] { return session.frame.get() == at + 5; }, 20));
		const std::vector<uint8_t> forward = session.readDomain("RAM");
		CHECK(replayed(at + 5) == forward);
		/* and one frame: the same frames back as they were, which matter */
		flip(2, 9);
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == at + 6; }, 20));
		const std::vector<uint8_t> stepped = session.readDomain("RAM");
		CHECK(replayed(at + 6) == stepped);
		for (int64_t f = 0; f < 20; f++) inputs.set(f, kept[static_cast<size_t>(f)]);
		inputs.resize(at);
		session.run("seek", {at}, error);
		CHECK(d.until([&] { return session.frame.get() == at; }, 20));
	}

	/* A long way back after an edit goes as a seek asked for goes, never in
	 * one run that keeps the window waiting (issue 406): a request the window
	 * waits on is answered on the way. With Turbo seek in pieces; without it
	 * played at the machine's speed, every frame drawn, the movie's frames
	 * played as they are even in recording mode, and stopped where it was */
	{
		const int64_t at = session.frame.get();
		const int64_t far = 200000;
		auto waitedMs = [&] {
			const auto began = std::chrono::steady_clock::now();
			std::string e;
			session.run("frameNow", {}, e);
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
		};
		/* the longest the window waited in the second and a half after an
		 * edit, while the way back went on; then that it got there */
		auto watchWayBack = [&](int64_t to, double &worst) {
			worst = 0;
			const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
			while (std::chrono::steady_clock::now() < end)
			{
				worst = std::max(worst, waitedMs());
				d.until([] { return false; }, 0.02);
			}
			return d.until([&] { return session.frame.get() == to && !session.running.get() && session.seekingTo.get() < 0; }, 60);
		};
		session.greenzonePeriod.set(0);
		roll.run("fill", {far}, error);
		session.run("seek", {far}, error);
		CHECK(d.until([&] { return session.frame.get() == far; }, 60));
		double worst = 0;
		roll.run("toggle", {int64_t{3}, static_cast<int64_t>(right)}, error);
		const auto began = std::chrono::steady_clock::now();
		CHECK(watchWayBack(far, worst));
		const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
		std::printf("turbo way back: %.0f ms, the window waited %.0f ms at most\n", took, worst);
		CHECK(took > 1000 && worst < 500);
		/* the green arrow kept for the edit after it */
		CHECK(session.restoreFrame.get() == far);
		/* played, at the machine's speed (here as fast as it goes) */
		roll.run("paint", {int64_t{100}, int64_t{199}, static_cast<int64_t>(right), true}, error);
		CHECK(d.until([&] { return session.frame.get() == far && !session.running.get(); }, 60));
		const int64_t near = 20000;
		session.run("seek", {near}, error);
		CHECK(d.until([&] { return session.frame.get() == near; }, 60));
		session.turboSeek.set(false);
		session.unthrottled.set(true);
		roll.run("toggle", {int64_t{3}, static_cast<int64_t>(right)}, error);
		CHECK(watchWayBack(near, worst));
		std::printf("played way back: the window waited %.0f ms at most\n", worst);
		CHECK(worst < 500 && session.restoreFrame.get() == near);
		/* a seek that plays takes the movie's frames as they are, recording
		 * mode or not (an edit turns recording off, as Chimera's TAStudio
		 * does, so it is turned on after the last edit) */
		session.autoRestore.set(false);
		roll.run("toggle", {int64_t{60}, static_cast<int64_t>(right)}, error);
		CHECK(d.until([&] { return session.frame.get() == 60 && !session.running.get(); }, 60));
		roll.run("toggle", {int64_t{60}, static_cast<int64_t>(right)}, error);
		session.autoRestore.set(true);
		session.recordingMode.set(true);
		session.run("seek", {int64_t{300}}, error);
		CHECK(d.until([&] { return session.frame.get() == 300 && !session.running.get(); }, 30));
		bool kept = session.recordingMode.get();
		for (int64_t f = 100; f <= 199; f++) kept = kept && (inputs.at(f).low() >> right & 1) != 0;
		CHECK(kept && (inputs.at(250).low() >> right & 1) == 0);
		session.recordingMode.set(false);
		session.unthrottled.set(false);
		session.turboSeek.set(true);
		session.greenzonePeriod.set(1);
		for (int64_t f = 100; f <= 199; f++) inputs.set(f, Buttons::first64(inputs.at(f).low() & ~(uint64_t{1} << right)));
		inputs.resize(at);
		session.run("seek", {at}, error);
		CHECK(d.until([&] { return session.frame.get() == at; }, 60));
	}

	/* An edit while the machine runs by itself: it goes back to the edit and
	 * runs on from there, as the old window did (issue 454: it was left
	 * paused). Paused, it stays paused. */
	{
		const int64_t at = session.frame.get();
		session.autoRestore.set(false);
		roll.run("fill", {at + 400}, error);
		session.run("play", {}, error);
		CHECK(d.until([&] { return session.running.get() && session.frame.get() >= at + 60; }, 30));
		int64_t lowest = INT64_MAX;
		Connection watch = session.frame.changed.connect([&] { lowest = std::min(lowest, session.frame.get()); });
		roll.run("toggle", {at + 10, static_cast<int64_t>(right)}, error);
		CHECK(d.until([&] { return lowest <= at + 11 && session.running.get() && session.frame.get() > at + 20; }, 30));
		session.run("pause", {}, error);
		CHECK(d.until([&] { return !session.running.get(); }, 20));
		const int64_t paused = session.frame.get();
		roll.run("toggle", {at + 10, static_cast<int64_t>(right)}, error);
		CHECK(d.until([&] { return session.frame.get() == at + 10; }, 30));
		d.until([] { return false; }, 0.3);
		CHECK(!session.running.get() && session.frame.get() == at + 10 && paused > at + 20);
		session.autoRestore.set(true);
		inputs.resize(at);
		session.run("seek", {at}, error);
		CHECK(d.until([&] { return session.frame.get() == at; }, 60));
	}

	/* restart: frame 0 again, the inputs kept */
	const int64_t logged = inputs.size();
	session.run("restart", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 0 && session.isOpen.get(); }, 30));
	CHECK(inputs.size() == logged);

	/* commands a view could not reach while closed */
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 10));
	CHECK(!session.run("play", {}, error) && error.find("cannot run now") != std::string::npos);
	return true;
}

/* RAM Search: after "not equal to the value at the start", the candidates are
 * exactly the addresses whose byte differs between two reads of RAM */
bool ramSearch(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	RamSearchViewModel search(d, session);
	RamWatchViewModel watches(d, session);
	search.setRamWatch(&watches);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get() && search.domains.get().find("RAM") != std::string::npos; }, 60));
	session.recordingMode.set(true);
	search.set("domain", std::string("RAM"), error);
	search.set("size", int64_t{1}, error);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 1; }, 10));
	const std::vector<uint8_t> before = session.readDomain("RAM");
	CHECK(!before.empty());
	CHECK(search.run("newSearch", {}, error).has_value());
	CHECK(d.until([&] { return search.searching.get() && search.count.get() == static_cast<int64_t>(before.size()); }, 20));
	CHECK(search.searchedDomain.get() == "RAM" && search.status.get().empty() && !search.rebootNeeded.get());
	{
		/* as Chimera writes the count */
		std::string expect = std::to_string(before.size());
		for (int at = static_cast<int>(expect.size()) - 3; at > 0; at -= 3) expect.insert(static_cast<size_t>(at), ",");
		CHECK(search.totalText.get() == expect + " addresses");
	}

	/* the walker walks down for ten frames */
	session.key("Down", true);
	for (int i = 0; i < 10; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 11; }, 20));
	session.key("Down", false);
	const std::vector<uint8_t> after = session.readDomain("RAM");
	std::vector<std::string> changed;
	const int digits = watch::addressDigits(static_cast<int64_t>(before.size()) - 1);
	for (size_t a = 0; a < before.size() && a < after.size(); a++)
		if (before[a] != after[a]) changed.push_back(watch::hex(static_cast<int64_t>(a), digits));
	CHECK(!changed.empty());
	search.set("compare", int64_t{0}, error); /* the previous value */
	search.set("op", int64_t{5}, error);      /* not equal */
	RowModel &rows = *search.rowLists()[0].model;
	/* the preview: the rows the search would remove are marked before it is made */
	d.until([] { return false; }, 0.1);
	int64_t marked = 0;
	for (int64_t r = 0; r < rows.rowCount(); r++) marked += rows.cell(r, 6) == Value(true);
	CHECK(marked == static_cast<int64_t>(before.size() - changed.size()));
	search.run("search", {}, error);
	CHECK(d.until([&] { return search.count.get() == static_cast<int64_t>(changed.size()); }, 20));
	CHECK(search.status.get() == std::to_string(before.size() - changed.size()) + " addresses removed");
	std::vector<std::string> listed;
	for (int64_t r = 0; r < rows.rowCount(); r++)
	{
		std::string a;
		fromValue(rows.cell(r, 0), a);
		listed.push_back(a);
	}
	std::sort(listed.begin(), listed.end());
	CHECK(listed == changed);
	/* the value column is the byte now, shown each way a byte can be, as Chimera names them */
	CHECK(search.displays.get() == "Unsigned\nSigned\nHex\nBinary");
	std::string address, shownValue;
	fromValue(rows.cell(0, 0), address);
	const uint8_t byte = after[std::stoul(address, nullptr, 16)];
	fromValue(rows.cell(0, 1), shownValue);
	CHECK(shownValue == std::to_string(byte));
	search.set("display", int64_t{2}, error);
	fromValue(rows.cell(0, 1), shownValue);
	CHECK(shownValue == watch::format(byte, 1, watch::Display::Hex));
	/* a specific value typed as shown: in hex, the candidates holding it are kept */
	const int64_t before2 = search.count.get();
	search.set("compare", int64_t{1}, error);
	search.set("op", int64_t{0}, error);
	search.set("specificValue", watch::format(byte, 1, watch::Display::Hex), error);
	CHECK(search.run("search", {}, error).has_value());
	CHECK(d.until([&] { return search.count.get() < before2 || search.status.get() == "0 addresses removed"; }, 20));
	d.until([] { return false; }, 0.1);
	for (int64_t r = 0; r < rows.rowCount(); r++)
	{
		fromValue(rows.cell(r, 1), shownValue);
		CHECK(shownValue == watch::format(byte, 1, watch::Display::Hex));
	}
	search.set("specificValue", std::string("0x10"), error);
	CHECK(!search.run("search", {}, error) && error == "\"0x10\" is not a value shown as Hex");
	search.set("specificValue", std::string(""), error);
	CHECK(!search.run("search", {}, error) && error == "Type a value to compare with");
	/* taken back, and done again */
	search.set("compare", int64_t{0}, error);
	search.set("op", int64_t{5}, error);
	CHECK(search.canUndo.get());
	search.run("undo", {}, error);
	CHECK(d.until([&] { return search.count.get() == static_cast<int64_t>(changed.size()); }, 20));
	search.run("undo", {}, error);
	CHECK(d.until([&] { return search.count.get() == static_cast<int64_t>(before.size()); }, 20));
	CHECK(search.status.get() == std::to_string(before.size() - changed.size()) + " addresses restored");
	CHECK(search.canRedo.get());
	search.run("redo", {}, error);
	CHECK(d.until([&] { return search.count.get() == static_cast<int64_t>(changed.size()); }, 20));
	/* picked, a range of them; the first removed */
	search.run("select", {int64_t{0}, std::string("only")}, error);
	CHECK(search.selectedCount.get() == 1 && rows.cell(0, 5) == Value(true) && search.canPoke.get());
	if (rows.rowCount() > 2)
	{
		search.run("select", {int64_t{2}, std::string("range")}, error);
		CHECK(search.selectedCount.get() == 3 && rows.cell(1, 5) == Value(true));
		search.run("select", {int64_t{1}, std::string("toggle")}, error);
		CHECK(search.selectedCount.get() == 2 && rows.cell(1, 5) == Value(false));
	}
	search.run("selectAll", {}, error);
	CHECK(search.selectedCount.get() == search.count.get());
	search.run("selectAll", {}, error);
	CHECK(search.selectedCount.get() == 0);
	/* Go to Address picks its row */
	std::string second;
	fromValue(rows.cell(1, 0), second);
	CHECK(search.run("goTo", {second}, error) == Value(int64_t{1}) && search.selectedCount.get() == 1 && rows.cell(1, 5) == Value(true));
	CHECK(search.run("goTo", {std::string("FFFFFF")}, error) == Value(int64_t{-1}));
	/* added to RAM Watch at the search's size and display */
	CHECK(search.run("addToRamWatch", {}, error) == Value(int64_t{1}) && watches.count.get() == 1);
	CHECK(watches.watches()[0].address == std::stoll(second, nullptr, 16) && watches.watches()[0].display == watch::Display::Hex);
	/* poked: the byte written */
	CHECK(search.run("pokeSelected", {std::string("7E")}, error) == Value(true) &&
		session.readDomain("RAM")[static_cast<size_t>(std::stoll(second, nullptr, 16))] == 0x7E);
	/* removed: taken out, and taken back */
	const int64_t left = search.count.get();
	search.run("removeSelected", {}, error);
	CHECK(d.until([&] { return search.count.get() == left - 1; }, 20) && search.status.get() == "1 address removed" && search.selectedCount.get() == 0);
	search.run("undo", {}, error);
	CHECK(d.until([&] { return search.count.get() == left; }, 20));
	/* sorted by address, then the other way round */
	search.run("sort", {std::string("Address")}, error);
	d.until([] { return false; }, 0.1);
	std::string first, last;
	fromValue(rows.cell(0, 0), first);
	fromValue(rows.cell(rows.rowCount() - 1, 0), last);
	CHECK(first <= last);
	search.run("sort", {std::string("Address")}, error);
	d.until([] { return false; }, 0.1);
	fromValue(rows.cell(0, 0), first);
	CHECK(first == last);
	/* saved as a .wch file and read back: the same candidates */
	const std::filesystem::path file = std::filesystem::temp_directory_path() /
		("chimera-test-search-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".wch");
	CHECK(search.run("save", {file.string()}, error).has_value() && search.status.get() == file.filename().string() + " saved");
	search.run("newSearch", {}, error);
	CHECK(d.until([&] { return search.count.get() == static_cast<int64_t>(before.size()); }, 20));
	CHECK(search.run("open", {file.string(), std::string("open")}, error) == Value(left));
	CHECK(d.until([&] { return search.count.get() == left; }, 20) && search.status.get() == file.filename().string() + " loaded");
	/* truncated by the same file: nothing left */
	search.run("open", {file.string(), std::string("truncate")}, error);
	CHECK(d.until([&] { return search.count.get() == 0; }, 20));
	CHECK(search.recentFiles.get() == file.string());
	std::error_code ec;
	std::filesystem::remove(file, ec);
	/* four bytes: seven ways, the same way kept where it fits, else the first */
	search.set("display", int64_t{3}, error);
	search.set("size", int64_t{4}, error);
	CHECK(search.displays.get().find("Float") != std::string::npos && search.display.get() == 3);
	search.set("display", int64_t{6}, error);
	search.set("size", int64_t{2}, error);
	CHECK(search.display.get() == 0);
	/* Fast mode: no change counts (the column goes), and a new search is needed */
	search.set("previousType", int64_t{2}, error);
	search.set("fast", true, error);
	CHECK(search.rebootNeeded.get() && search.previousType.get() == 1 && search.hiddenColumns.get() == "Diff,Changes");
	search.set("fast", false, error);
	CHECK(search.hiddenColumns.get() == "Diff");
	/* a bus is one of the domains, after the core's own (issue 456: Ruffle's memory is a bus alone, and the window
	 * offered nothing to search). The synth's "Bus" says 6144 of its 196608 bytes are live, 6152 kept whole to
	 * eights (the largest candidate, 8 bytes), and is searched there;
	 * "Bus (peeks)" says nothing, so all of it is */
	CHECK(search.domains.get() == "RAM,VRAM,Bus,Bus (peeks)");
	search.set("size", int64_t{1}, error);
	search.set("domain", std::string("Bus"), error);
	search.run("newSearch", {}, error);
	CHECK(d.until([&] { return search.searchedDomain.get() == "Bus" && search.count.get() == 6152; }, 20));
	search.set("domain", std::string("Bus (peeks)"), error);
	search.run("newSearch", {}, error);
	CHECK(d.until([&] { return search.searchedDomain.get() == "Bus (peeks)" && search.count.get() == 0x30000; }, 20));
	/* in Fast mode the list reads each value as it shows it, on the window's thread, which may not call the
	 * core: it reads copies the machine's thread makes (the list called the core there and the program ended) */
	search.set("fast", true, error);
	search.set("domain", std::string("Bus"), error);
	search.run("newSearch", {}, error);
	CHECK(d.until([&] { return search.searchedDomain.get() == "Bus" && search.count.get() == 6152 && search.fast.get(); }, 20));
	{
		RowModel &busRows = *search.rowLists()[0].model;
		std::string address, byte;
		fromValue(busRows.cell(0, 0), address);
		fromValue(session.run("readMemory", {std::string("Bus"), static_cast<int64_t>(std::stoll(address, nullptr, 16)), int64_t{1}}, error)
			.value_or(Value()), byte);
		const std::string want = byte.size() == 1 ? std::to_string(static_cast<uint8_t>(byte[0])) : "?";
		CHECK(d.until([&] {
			std::string shown;
			fromValue(busRows.cell(0, 1), shown);
			return shown == want;
		}, 20));
	}
	search.set("fast", false, error);
	{
		/* a bus read as it reads, written through the core (into the RAM byte "Bus" mirrors there), and frozen */
		const auto busByte = [](const std::vector<uint8_t> &r, int64_t a) {
			return static_cast<char>(r[static_cast<size_t>(a & 4095)] ^ static_cast<uint8_t>(a >> 12) ^ static_cast<uint8_t>(a * 7));
		};
		const int64_t at = 0x1a00; /* RAM's 0xa00, which the walker leaves alone */
		CHECK(session.run("readMemory", {std::string("Bus"), at, int64_t{1}}, error) == Value(std::string(1, busByte(session.readDomain("RAM"), at))));
		CHECK(session.run("writeMemory", {std::string("Bus"), at, std::string("\x5a")}, error).has_value());
		CHECK(session.run("readMemory", {std::string("Bus"), at, int64_t{1}}, error) == Value(std::string("\x5a")));
		CHECK(!session.run("writeMemory", {std::string("Bus (peeks)"), at, std::string("\x5a")}, error).has_value());
		SessionViewModel::Freeze f;
		f.domain = "Bus";
		f.address = at;
		f.value = 0x77;
		CHECK(session.freeze(f, error));
		const int64_t was = session.frame.get();
		session.run("frameAdvance", {}, error);
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == was + 2; }, 20));
		CHECK(session.run("readMemory", {std::string("Bus"), at, int64_t{1}}, error) == Value(std::string("\x77")));
		session.unfreezeAll();
	}
	{
		/* 8 bytes (issue 474), in RAM the walker leaves alone: a double found by its value typed as shown, a
		 * signed difference below zero, and an 8-byte freeze */
		search.set("domain", std::string("RAM"), error);
		search.set("bigEndian", false, error);
		search.set("checkMisaligned", false, error);
		search.set("size", int64_t{8}, error);
		CHECK(search.displays.get() == "Unsigned\nSigned\nHex\nDouble");
		const std::string bits440("\x00\x00\x00\x00\x00\x80\x7B\x40", 8);
		CHECK(session.run("writeMemory", {std::string("RAM"), int64_t{0xa08}, bits440}, error).has_value());
		CHECK(search.run("newSearch", {}, error).has_value());
		const int64_t qwords = static_cast<int64_t>(session.readDomain("RAM").size() / 8);
		CHECK(d.until([&] { return search.searching.get() && search.count.get() == qwords; }, 20));
		search.set("display", int64_t{3}, error);
		search.set("compare", int64_t{1}, error);
		search.set("op", int64_t{0}, error);
		search.set("specificValue", std::string("440"), error);
		CHECK(search.run("search", {}, error).has_value());
		CHECK(d.until([&] { return search.count.get() == 1; }, 20));
		std::string where, shown;
		fromValue(rows.cell(0, 0), where);
		fromValue(rows.cell(0, 1), shown);
		CHECK(where == watch::hex(0xa08, digits) && shown == "440");
		/* -5 since the last search: 10 then 5, as signed 8-byte numbers */
		CHECK(session.run("writeMemory", {std::string("RAM"), int64_t{0xa08}, std::string("\x0a\0\0\0\0\0\0\0", 8)}, error).has_value());
		search.set("display", int64_t{1}, error);
		CHECK(search.run("newSearch", {}, error).has_value());
		CHECK(d.until([&] { return search.searching.get() && search.count.get() == qwords; }, 20));
		CHECK(session.run("writeMemory", {std::string("RAM"), int64_t{0xa08}, std::string("\x05\0\0\0\0\0\0\0", 8)}, error).has_value());
		/* a detailed search's values are the last frame's */
		const int64_t at5 = session.frame.get();
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == at5 + 1; }, 20));
		search.set("compare", int64_t{4}, error);
		search.set("difference", std::string("-5"), error);
		CHECK(search.run("search", {}, error).has_value());
		CHECK(d.until([&] { return search.count.get() == 1; }, 20));
		fromValue(rows.cell(0, 0), where);
		CHECK(where == watch::hex(0xa08, digits));
		SessionViewModel::Freeze f;
		f.domain = "RAM";
		f.address = 0xa10;
		f.size = 8;
		f.value = 0x0123456789ABCDEFull;
		CHECK(session.freeze(f, error));
		const int64_t was = session.frame.get();
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == was + 1; }, 20));
		CHECK(session.run("readMemory", {std::string("RAM"), int64_t{0xa10}, int64_t{8}}, error) == Value(std::string("\xef\xcd\xab\x89\x67\x45\x23\x01")));
		session.unfreezeAll();
		search.set("compare", int64_t{0}, error);
		search.set("display", int64_t{0}, error);
		search.set("size", int64_t{1}, error);
	}
	/* the window opened starts a search of the domain picked, and so does each machine opened while it is, as
	 * Chimera's (issue 456: nothing was listed until New Search) */
	search.set("domain", std::string("RAM"), error);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !search.searching.get() && search.count.get() == 0; }, 20));
	search.set("windowOpen", true, error);
	d.until([] { return false; }, 0.2);
	CHECK(!search.searching.get());
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return search.searching.get() && search.searchedDomain.get() == "RAM" && search.count.get() == 4096; }, 60));
	search.set("windowOpen", false, error);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !search.searching.get(); }, 20));
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get() && search.domains.get().find("RAM") != std::string::npos; }, 60));
	d.until([] { return false; }, 0.2);
	CHECK(!search.searching.get());
	search.set("windowOpen", true, error);
	CHECK(d.until([&] { return search.searching.get() && search.count.get() == 4096; }, 20));
	/* the machine closing ends the search: its memory goes with it */
	session.run("close", {}, error);
	CHECK(d.until([&] { return !search.searching.get() && search.count.get() == 0; }, 20));
	return true;
}

/* Which settings apply: a setting naming machines belongs to them alone,
 * the machine being what the package's machineSetting says */
/* Chimera's setting types of issue 358: uint, long and ulong hold their C types' ranges exactly, a type left
 * out is inferred wider past an int's range, and a datetime is typed as Chimera
 * shows it, in UTC, and kept as its seconds since 1970 */
void settingTypes()
{
	json::Json decl;
	std::string error;
	CHECK(json::parse(R"([
		{"name": "u", "type": "uint", "default": 0},
		{"name": "l", "type": "long", "default": 0},
		{"name": "ul", "type": "ulong", "default": 0},
		{"name": "bounded", "type": "ulong", "default": 1, "min": 1, "max": 18446744073709551614},
		{"name": "clock", "type": "datetime", "default": 946684800},
		{"name": "after", "type": "datetime", "default": 946684800, "min": 946684800},
		{"name": "big", "default": 5000000000},
		{"name": "huge", "default": 18446744073709551615},
		{"name": "small", "default": 8}
	])", decl, error));
	SettingsForm form;
	form.declare(decl.items, "");
	json::Json none;
	none.kind = json::Json::Kind::Object;
	form.setValues(none);
	form.evaluate();
	auto written = [&](const std::string &name) {
		const json::Json *v = form.values().find(name);
		return v != nullptr ? json::write(*v) : std::string("none");
	};
	/* each whole-number type holds what its C type holds, exactly */
	CHECK(form.set("u", int64_t{4294967295}, error) && written("u") == "4294967295");
	CHECK(!form.set("u", int64_t{-1}, error) && error == "u goes from 0 to 4294967295");
	CHECK(!form.set("u", std::string("5000000000"), error));
	CHECK(form.set("l", std::string("-9223372036854775808"), error) && written("l") == "-9223372036854775808");
	CHECK(form.set("ul", std::string("18446744073709551615"), error) && written("ul") == "18446744073709551615");
	CHECK(!form.set("ul", int64_t{-5}, error) && !form.set("ul", std::string("12x"), error) && error == "ul is a whole number");
	/* what the window is given: the digits, every one of them */
	CHECK(SettingsForm::valueOf(*form.declaration("ul"), form.values()) == Value(std::string("18446744073709551615")));
	/* declared bounds kept exactly at 64 bits */
	CHECK(!form.set("bounded", std::string("18446744073709551615"), error) && error == "bounded goes from 1 to 18446744073709551614");
	CHECK(form.set("bounded", std::string("18446744073709551614"), error) && written("bounded") == "18446744073709551614");
	/* a default past an int's range is a wider type */
	CHECK(SettingsForm::typeOf(*form.declaration("big")) == "long" && SettingsForm::typeOf(*form.declaration("huge")) == "ulong");
	CHECK(SettingsForm::typeOf(*form.declaration("small")) == "int");
	/* a date and time: shown as Chimera shows it, typed in its three forms, kept as seconds */
	CHECK(SettingsForm::valueOf(*form.declaration("clock"), form.values()) == Value(std::string("2000-01-01 00:00:00")));
	CHECK(form.set("clock", std::string("2000-01-01"), error) && written("clock") == "946684800");
	CHECK(form.set("clock", std::string("2100-01-01 00:00"), error) && written("clock") == "4102444800");
	CHECK(form.set("clock", std::string("1969-12-31 00:00:00"), error) && written("clock") == "-86400");
	CHECK(form.set("clock", std::string("2010-06-15 12:30:00"), error) && written("clock") == "1276605000");
	CHECK(!form.set("clock", std::string("15/06/2010"), error) && error == "clock is a date and time, written as 2000-01-01 00:00:00 (UTC)");
	CHECK(!form.set("clock", std::string("2001-02-29"), error));
	CHECK(SettingsForm::dateText(253402300799) == "9999-12-31 23:59:59" && SettingsForm::dateText(-62135596800) == "0001-01-01 00:00:00");
	CHECK(!form.set("after", std::string("1990-01-01"), error) && error == "after goes from 2000-01-01 00:00:00 to 9999-12-31 23:59:59");
	/* the values reach the core with every digit */
	CHECK(json::write(form.recorded()).find("\"ul\": 18446744073709551615") != std::string::npos);
}

void settingsByMachine()
{
	json::Json decl;
	std::string error;
	CHECK(json::parse(R"([
		{"name": "machine", "type": "enum", "options": ["pc", "pc98"], "default": "pc"},
		{"name": "everywhere", "type": "bool", "default": false},
		{"name": "sound", "type": "enum", "options": ["sb", "none"], "default": "sb", "when": ["pc"]},
		{"name": "fm", "type": "bool", "default": true, "when": ["pc98"]}
	])", decl, error));
	json::Json values;
	values.kind = json::Json::Kind::Object;
	auto names = [&](const std::vector<size_t> &shown) {
		std::string out;
		for (size_t i : shown) out += decl.items[i].find("name")->text + " ";
		return out;
	};
	CHECK(names(SettingsViewModel::applicable(decl.items, "{}", values, "machine")) == "machine everywhere sound ");
	json::Json pc98;
	CHECK(json::parse(R"({"machine": "pc98"})", pc98, error));
	CHECK(names(SettingsViewModel::applicable(decl.items, "{}", pc98, "machine")) == "machine everywhere fm ");
	/* a package with no machineSetting shows them all */
	CHECK(names(SettingsViewModel::applicable(decl.items, "{}", values, "")) == "machine everywhere sound fm ");
	/* one setting by its name for a bug report, at its default or not, only
	 * where it applies, and offered on its own window too (issue 698) */
	SettingsForm form;
	form.declare(decl.items, "machine");
	form.unlist("sound");
	form.setValues(values);
	form.evaluate();
	std::optional<SettingsForm::Changed> sound = form.named("sound");
	CHECK(sound && sound->label == "sound" && sound->value == "sb" && sound->standard == "sb" && sound->name == "sound");
	CHECK(!form.named("fm") && !form.named("nothing"));
	json::Json noSound;
	CHECK(json::parse(R"({"sound": "none"})", noSound, error));
	form.setValues(noSound);
	form.evaluate();
	CHECK(form.named("sound") && form.named("sound")->value == "none" && form.named("sound")->standard == "sb");
	form.setValues(pc98);
	form.evaluate();
	CHECK(!form.named("sound") && form.named("fm") && form.named("fm")->value == "true");
}

/* Settings: the synthetic core declares one, the byte its RAM starts filled
 * with. Set and applied, the machine starts again with it, and its RAM says so */
bool settings(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	SettingsViewModel settings(d, session);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get() && settings.shown.get() == 1; }, 60));
	RowModel &rows = *settings.rowLists()[0].model;
	std::string name, type;
	fromValue(rows.cell(0, SettingsViewModel::kName), name);
	fromValue(rows.cell(0, SettingsViewModel::kType), type);
	CHECK(name == "initFillByte" && type == "int");
	int64_t value = -1;
	fromValue(rows.cell(0, SettingsViewModel::kValue), value);
	CHECK(value == 0);
	auto filled = [&](uint8_t b) {
		const std::vector<uint8_t> ram = session.readDomain("RAM");
		return std::count(ram.begin(), ram.end(), b);
	};
	const auto zeros = filled(0);
	CHECK(zeros > 1000); /* most of the 4 KiB is never written by the game */

	/* refused: out of range, not declared, not a number */
	CHECK(!settings.run("set", {std::string("initFillByte"), int64_t{256}}, error) && error.find("goes from 0 to 255") != std::string::npos);
	CHECK(!settings.run("set", {std::string("nothing"), int64_t{1}}, error) && error.find("no setting nothing") != std::string::npos);
	CHECK(!settings.run("set", {std::string("initFillByte"), std::string("lots")}, error));

	/* set, discarded, set again, applied; a value set updates its row in
	 * place, so a list keeps where it was scrolled to (issue 417) */
	int resets = 0;
	Connection resetSeen = rows.reset.connect([&] { resets++; });
	CHECK(settings.run("set", {std::string("initFillByte"), int64_t{171}}, error).has_value());
	CHECK(resets == 0);
	resetSeen.disconnect();
	CHECK(settings.pending.get());
	bool edited = false;
	fromValue(rows.cell(0, SettingsViewModel::kEdited), edited);
	CHECK(edited);
	settings.run("discard", {}, error);
	CHECK(!settings.pending.get());
	settings.run("set", {std::string("initFillByte"), int64_t{171}}, error);
	const int64_t opensBefore = session.opens.get();
	/* the answer comes after the machine has opened again, and the reload's own
	 * word may follow it at once: heard as it is said, not looked for after */
	bool startedAgain = false;
	Connection said = settings.status.changed.connect([&] {
		if (settings.status.get().find("started again") != std::string::npos) startedAgain = true;
	});
	settings.run("apply", {}, error);
	CHECK(d.until([&] { return session.opens.get() > opensBefore && !settings.pending.get() && startedAgain; }, 60));
	said.disconnect();
	CHECK(filled(0xAB) >= zeros); /* the machine started with its RAM filled with 171 */
	fromValue(rows.cell(0, SettingsViewModel::kValue), value);
	CHECK(value == 171);
	/* and the restart (File > Restart) keeps it */
	const int64_t opensAgain = session.opens.get();
	session.run("restart", {}, error);
	CHECK(d.until([&] { return session.opens.get() > opensAgain; }, 60));
	CHECK(filled(0xAB) >= zeros);
	/* another game starts from the package's own settings */
	const int64_t opensThird = session.opens.get();
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.opens.get() > opensThird; }, 60));
	CHECK(filled(0) == zeros);
	return true;
}

std::string readFile(const std::filesystem::path &p)
{
	std::ifstream in(p, std::ios::binary);
	std::stringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

/* One part of a project file, a zip (owner, 2026-11-02): "" when it has none */
static std::string projectPart(const std::filesystem::path &file, const char *part)
{
	mz_zip_archive zip{};
	if (mz_zip_reader_init_file(&zip, file.string().c_str(), 0) == MZ_FALSE) return {};
	std::string out;
	size_t len = 0;
	if (void *data = mz_zip_reader_extract_file_to_heap(&zip, part, &len, 0))
	{
		out.assign(static_cast<const char *>(data), len);
		mz_free(data);
	}
	mz_zip_reader_end(&zip);
	return out;
}

/* what a project file says, to look through: project.json and its input's lines */
static std::string projectText(const std::filesystem::path &file)
{
	return projectPart(file, "project.json") + projectPart(file, "input.input");
}

/* A project made with one build of a core and opened with another (issue 614).
 * The other build is the same package with one more file in it: the same core
 * and version, another SHA1. Saving the project names the build it runs on,
 * so the next open says nothing; a branch made on the first build is replayed
 * once on the second, and loaded from its own state after that. */
bool otherBuild(const char *package, const char *rom, const std::string &movies)
{
	namespace fs = std::filesystem;
	const std::string movie = readFile(movies + "/gridWalker.win.txt");
	if (movie.empty())
	{
		std::printf("SKIP the other-build tests: the witness's movie is missing\n");
		return false;
	}
	std::string log = "[Input]\nLogKey:#P1 Up|P1 Down|P1 Left|P1 Right|P1 A|P1 B|P1 Select|P1 Start|\n";
	int64_t end = 0;
	std::istringstream lines(movie);
	for (std::string l; std::getline(lines, l);)
	{
		if (!l.empty() && l.back() == '\r') l.pop_back();
		if (!l.empty() && l[0] == '|')
		{
			log += l + "\n";
			end++;
		}
	}
	log += "[/Input]\n";
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-build-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "gridWalker.testrom");
	const std::string a = (dir / "a.chimeraCore").string(), b = (dir / "b.chimeraCore").string();
	fs::copy_file(package, a);
	fs::copy_file(package, b);
	{
		const char *extra = "a later build of the same core\n";
		CHECK(mz_zip_add_mem_to_archive_file_in_place(b.c_str(), "build-note.txt", extra, std::strlen(extra), nullptr, 0, MZ_DEFAULT_LEVEL));
	}
	/* a third build, to be put in the second one's place while it runs */
	const std::string c = (dir / "c.chimeraCore").string();
	fs::copy_file(package, c);
	{
		const char *extra = "a third build of the same core\n";
		CHECK(mz_zip_add_mem_to_archive_file_in_place(c.c_str(), "build-note.txt", extra, std::strlen(extra), nullptr, 0, MZ_DEFAULT_LEVEL));
	}
	std::string shaA, shaB, version;
	for (const auto &[path, sha] : {std::pair<std::string, std::string *>{a, &shaA}, {b, &shaB}})
		if (ce_package *pk = ce_package_open(path.c_str(), nullptr))
		{
			*sha = ce_package_sha1(pk) != nullptr ? ce_package_sha1(pk) : "";
			if (sha == &shaA)
			{
				uint64_t len = 0;
				const uint8_t *cfg = ce_package_entry(pk, "waterbox.config", &len);
				json::Json j;
				std::string why;
				if (cfg != nullptr && json::parse(std::string_view(reinterpret_cast<const char *>(cfg), static_cast<size_t>(len)), j, why))
					if (const json::Json *v = j.find("version")) version = v->text;
			}
			ce_package_free(pk);
		}
	CHECK(!shaA.empty() && !shaB.empty() && shaA != shaB);
	{
		ce_project *made = ce_project_new();
		const char *err = nullptr;
		ce_project_set_title(made, "gridWalker.win");
		/* made with an older version name, to see the version change too */
		ce_project_set_core(made, "Synth", "an older build", shaA.c_str());
		ce_project_header_set(made, "MovieVersion", "Chimera Project File v1.1");
		ce_project_header_set(made, "Platform", "Synth");
		ce_project_file_add(made, "gridWalker.testrom", "rom", (dir / "gridWalker.testrom").string().c_str(), &err);
		ce_project_set_log_text(made, log.data(), log.size());
		ce_project_save(made, (dir / "p.chimeraProject").string().c_str(), &err);
		ce_project_free(made);
	}
	auto pinOf = [&](const fs::path &file) {
		ce_project *p = ce_project_open(file.string().c_str(), nullptr);
		std::string sha, v;
		if (p != nullptr)
		{
			sha = ce_project_core_sha1(p);
			v = ce_project_core_version(p);
			ce_project_free(p);
		}
		return std::make_pair(sha, v);
	};
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.autoRestore.set(true);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	std::string error;
	const fs::path file = dir / "p.chimeraProject";
	const fs::path cache = dir / "cache";
	session.cacheFolder.set(cache.string());
	auto openWith = [&](const std::string &pkg) {
		const int64_t was = session.opens.get();
		session.run("openProject", {file.string(), pkg}, error);
		const bool ok = d.until([&] { return session.opens.get() > was && session.projectPath.get() == file.string(); }, 60);
		d.until([] { return false; }, 0.1);
		return ok;
	};
	const std::string note = "not the package the project was made with";
	auto saveIt = [&] {
		const std::string before = readFile(file);
		session.run("saveProject", {std::string()}, error);
		return d.until([&] { return readFile(file) != before; }, 20);
	};
	/* a branch made on the first build, which the project keeps no state of in its file */
	CHECK(openWith(a));
	CHECK(session.status.get().find(note) == std::string::npos);
	session.run("seek", {end}, error);
	CHECK(d.until([&] { return session.frame.get() == end; }, 30));
	CHECK(branches.run("create", {std::string("win")}, error).has_value());
	CHECK(d.until([&] { return branches.made.get() == 1; }, 30));
	/* the branch's own state file and its note (loading a branch also keeps the movie it replaces, for Undo, in another) */
	auto stemOf = [&] {
		std::string t;
		fromValue(branches.rowLists()[0].model->cell(0, 4), t);
		return t;
	};
	auto branchFile = [&](const char *extension) {
		std::error_code ec;
		for (const auto &e : fs::recursive_directory_iterator(cache, ec))
			if (e.path().filename() == stemOf() + extension) return e.path();
		return fs::path();
	};
	CHECK(!stemOf().empty() && !branchFile(".state").empty() && !branchFile(".note").empty());
	const std::string firstNote = readFile(branchFile(".note"));
	CHECK(saveIt());
	CHECK(pinOf(file).first == shaA);
	/* on the other build: said, and a save changes what the file says */
	CHECK(openWith(b));
	CHECK(session.status.get().find(note) != std::string::npos);
	CHECK(pinOf(file).first == shaA);
	/* the machine away from the branch's frame, as a person leaves it */
	auto spoil = [&] {
		session.run("seek", {int64_t{5}}, error);
		CHECK(d.until([&] { return session.frame.get() == 5; }, 30));
	};
	auto loadIt = [&](bool fromState) {
		const int64_t was = branches.loads.get();
		CHECK(branches.run("load", {int64_t{0}}, error).has_value());
		CHECK(d.until([&] { return branches.loads.get() > was && session.frame.get() == end; }, 30));
		d.until([] { return false; }, 0.1);
		CHECK(branches.loadedFromState.get() == fromState);
	};
	/* the branch of the first build: replayed this once, from a state of the second build after that */
	CHECK(branches.count.get() == 1);
	spoil();
	loadIt(false);
	/* a state of this build was stored in its place, whole */
	CHECK(!readFile(branchFile(".state")).empty());
	CHECK(readFile(branchFile(".note")) != firstNote && readFile(branchFile(".note")).find("frame " + std::to_string(end)) != std::string::npos);
	spoil();
	loadIt(true);
	spoil();
	loadIt(true);
	/* the file at the second build's path is replaced by a third build while it
	 * runs: a save names the build that runs, not the file now there */
	fs::copy_file(b, b + ".kept");
	fs::copy_file(c, b + ".new");
	fs::rename(b + ".new", b);
	CHECK(saveIt());
	CHECK(pinOf(file) == std::make_pair(shaB, version));
	fs::remove(b);
	fs::rename(b + ".kept", b);
	CHECK(openWith(b));
	CHECK(session.status.get().find(note) == std::string::npos);
	/* and the branch loads from its state in the new session as well */
	session.run("seek", {int64_t{5}}, error);
	CHECK(d.until([&] { return session.frame.get() == 5; }, 30));
	loadIt(true);
	/* closed before its folder goes: Windows keeps a file the session has open */
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* A project: the synthetic game's winning movie, played to its end, leaves
 * the machine's memory exactly as the witness's recorded run does; saved and
 * opened again, it holds the same inputs, and an edit survives the trip. */
bool project(const char *package, const char *rom, const std::string &movies, const std::string &goldens)
{
	namespace fs = std::filesystem;
	const std::string movie = readFile(movies + "/gridWalker.win.txt");
	const std::string ram = readFile(goldens + "/gridWalker.win.ram.bin"), vram = readFile(goldens + "/gridWalker.win.vram.bin");
	if (movie.empty() || ram.empty() || vram.empty())
	{
		std::printf("SKIP the project tests: the witness's movie or goldens are missing\n");
		return false;
	}
	std::vector<std::string> entries;
	std::istringstream lines(movie);
	for (std::string l; std::getline(lines, l);)
	{
		if (!l.empty() && l.back() == '\r') l.pop_back();
		if (!l.empty() && l[0] == '|') entries.push_back(l);
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-vm-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "gridWalker.testrom");
	char sha[41];
	const std::string romBytes = readFile(rom);
	ce_sha1_hex(reinterpret_cast<const uint8_t *>(romBytes.data()), romBytes.size(), sha);
	{
		std::string log = "[Input]\nLogKey:#P1 Up|P1 Down|P1 Left|P1 Right|P1 A|P1 B|P1 Select|P1 Start|\n";
		for (const std::string &e : entries) log += e + "\n";
		log += "[/Input]\n";
		ce_project *made = ce_project_new();
		const char *err = nullptr;
		ce_project_set_title(made, "gridWalker.win");
		ce_project_set_core(made, "Synth", "", "");
		ce_project_header_set(made, "MovieVersion", "Chimera Project File v1.1");
		ce_project_header_set(made, "Platform", "Synth");
		ce_project_file_add(made, "gridWalker.testrom", "rom", (dir / "gridWalker.testrom").string().c_str(), &err);
		ce_project_set_log_text(made, log.data(), log.size());
		ce_project_save(made, (dir / "p.chimeraProject").string().c_str(), &err);
		ce_project_free(made);
	}

	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	/* edits before the current frame run the machine back to where it was */
	session.autoRestore.set(true);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	std::string error;
	auto openIt = [&](const fs::path &p) {
		std::string e;
		const int64_t was = session.opens.get();
		session.run("openProject", {(p).string(), std::string(package)}, e);
		return d.until([&] { return session.opens.get() > was && session.projectPath.get() == p.string(); }, 60);
	};
	CHECK(openIt(dir / "p.chimeraProject"));
	if (!session.isOpen.get())
	{
		std::fprintf(stderr, "FAIL: the project did not open: %s\n", session.status.get().c_str());
		failures++;
		return true;
	}
	CHECK(session.projectTitle.get() == "gridWalker.win");
	CHECK(session.recentProjects.get() == (dir / "p.chimeraProject").string());
	CHECK(roll.frameCount.get() == static_cast<int64_t>(entries.size()));
	CHECK(inputs.at(0).low() == 0 && inputs.at(1).low() == (uint64_t{1} << 1)); /* "|.D......|" is P1 Down */

	/* played to its end: the witness's memory, byte for byte */
	const int64_t end = static_cast<int64_t>(entries.size());
	session.run("seek", {end}, error);
	CHECK(d.until([&] { return session.frame.get() == end; }, 30));
	CHECK(session.readDomain("RAM") == std::vector<uint8_t>(ram.begin(), ram.end()));
	CHECK(session.readDomain("VRAM") == std::vector<uint8_t>(vram.begin(), vram.end()));
	/* the comparison can fail: without its Down presses the movie ends elsewhere
	 * (it does not notice a shift of one frame: this movie ends the same way) */
	roll.run("paint", {int64_t{0}, end - 1, int64_t{1}, false}, error);
	CHECK(d.until([&] { return session.frame.get() == end && session.greenEnd.get() == end; }, 30));
	CHECK(session.readDomain("RAM") != std::vector<uint8_t>(ram.begin(), ram.end()));
	CHECK(openIt(dir / "p.chimeraProject"));

	/* saved and opened again: the same inputs, and the same input text */
	session.run("saveProject", {(dir / "saved.chimeraProject").string()}, error);
	CHECK(d.until([&] { return session.projectPath.get() == (dir / "saved.chimeraProject").string(); }, 20));
	std::vector<Buttons> before(entries.size()), after(entries.size());
	inputs.read(0, before);
	CHECK(openIt(dir / "saved.chimeraProject"));
	inputs.read(0, after);
	CHECK(before == after && inputs.size() == end);
	CHECK(projectText(dir / "saved.chimeraProject").find("|.D......|") != std::string::npos);

	/* File > Restart on a project: frame 0 again, the movie as edited */
	{
		const uint64_t was = inputs.at(40).low();
		roll.run("toggle", {int64_t{40}, int64_t{5}}, error);
		const int64_t opensBefore = session.opens.get();
		session.run("restart", {}, error);
		CHECK(d.until([&] { return session.opens.get() > opensBefore; }, 30));
		CHECK(session.isOpen.get() && session.frame.get() == 0 && session.projectPath.get() == (dir / "saved.chimeraProject").string());
		CHECK(inputs.at(40).low() == (was ^ (uint64_t{1} << 5)));
		roll.run("toggle", {int64_t{40}, int64_t{5}}, error);
	}

	/* markers survive the trip too */
	roll.run("addMarker", {int64_t{30}, std::string("the corner")}, error);
	roll.run("addMarker", {int64_t{12}, std::string("turn")}, error);
	CHECK(roll.markerCount.get() == 2);
	CHECK((roll.rowLists()[0].model->rowFlags(12) & PianoRollViewModel::kMarker) != 0);
	CHECK(roll.rowLists()[0].model->rowNote(30) == "the corner");
	/* the run's own markers count too: Last input when it comes between, Run start before */
	const int64_t lastIn = roll.lastInputFrame.get();
	CHECK(roll.runEndFrame.get() == inputs.size() - 1);
	CHECK(std::get<int64_t>(*roll.run("nextMarker", {int64_t{12}}, error)) == (lastIn > 12 && lastIn < 30 ? lastIn : 30));
	CHECK(std::get<int64_t>(*roll.run("previousMarker", {int64_t{12}}, error)) == (lastIn > 0 && lastIn < 12 ? lastIn : 0));
	CHECK(!roll.run("removeMarker", {int64_t{13}}, error) && error == "no marker on frame 13");
	const std::string beforeMarkers = readFile(dir / "saved.chimeraProject");
	session.run("saveProject", {std::string()}, error);
	CHECK(d.until([&] { return readFile(dir / "saved.chimeraProject") != beforeMarkers; }, 20));
	CHECK(openIt(dir / "p.chimeraProject"));
	CHECK(roll.markerCount.get() == 0); /* the other project has none */
	/* the newest first, each once */
	CHECK(session.recentProjects.get() == (dir / "p.chimeraProject").string() + "\n" + (dir / "saved.chimeraProject").string());
	/* the same project spelt another way ('/' on Windows, a "./" in it) is
	 * still one line, written the system's way (issue 556) */
	CHECK(openIt(fs::path(dir.generic_string() + "/./saved.chimeraProject")));
	CHECK(session.recentProjects.get() == (dir / "saved.chimeraProject").string() + "\n" + (dir / "p.chimeraProject").string());
	CHECK(openIt(dir / "saved.chimeraProject"));
	CHECK(roll.markerCount.get() == 2 && roll.rowLists()[0].model->rowNote(12) == "turn");
	RowModel &marks = *roll.rowLists()[1].model;
	int64_t firstFrame = -1;
	fromValue(marks.cell(0, 0), firstFrame);
	/* the run's own three first, then the person's; and none of the three written in the project */
	std::string firstText;
	fromValue(marks.cell(0, 1), firstText);
	CHECK(marks.rowCount() == 5 && firstFrame == 0 && firstText == "Run start");
	{
		const std::string saved = projectText(dir / "saved.chimeraProject");
		CHECK(saved.find("Run start") == std::string::npos && saved.find("Last input") == std::string::npos && saved.find("Run end") == std::string::npos);
	}
	roll.run("removeMarker", {int64_t{12}}, error);
	CHECK(roll.markerCount.get() == 1);

	/* an edit survives the trip: P1 A on frame 10 */
	const std::string unedited = readFile(dir / "saved.chimeraProject");
	roll.run("toggle", {int64_t{10}, int64_t{4}}, error);
	session.run("saveProject", {std::string()}, error);
	CHECK(d.until([&] { return readFile(dir / "saved.chimeraProject") != unedited; }, 20));
	CHECK(openIt(dir / "p.chimeraProject"));
	CHECK(inputs.at(10) == before[10]);
	CHECK(openIt(dir / "saved.chimeraProject"));
	CHECK(inputs.at(10) == (before[10] | Buttons::first64(uint64_t{1} << 4)));
	/* branches: the winning movie kept at its end, the movie spoiled, the
	 * branch loaded - and the machine is where the winning movie leaves it.
	 * With a project open a branch keeps its state in the cache folder, so
	 * loading it is a state load, not a replay. */
	const fs::path cache = dir / "cache";
	session.cacheFolder.set(cache.string());
	auto filesNamed = [&](const char *extension) {
		std::vector<fs::path> found;
		std::error_code ec;
		for (const auto &e : fs::recursive_directory_iterator(cache, ec))
			if (e.path().extension() == extension) found.push_back(e.path());
		return found;
	};
	auto shown = [&] {
		Picture::Frame f;
		session.screen.takeIfNewer(~uint64_t{0}, f);
		return f.pixels;
	};
	CHECK(openIt(dir / "p.chimeraProject"));
	session.run("seek", {end}, error);
	CHECK(d.until([&] { return session.frame.get() == end; }, 30));
	d.until([] { return false; }, 0.1);
	const std::vector<uint32_t> winPicture = shown();
	CHECK(branches.run("create", {std::string("win")}, error).has_value() && branches.count.get() == 1);
	/* the branch made is the one picked, so Update acts on it (issue 490) */
	CHECK(branches.selected.get() == 0 && branches.current.get() == 0);
	CHECK(d.until([&] { return branches.made.get() == 1; }, 30));
	CHECK(filesNamed(".state").size() == 1 && filesNamed(".note").size() == 1);
	roll.run("addMarker", {int64_t{20}, std::string("in the branch")}, error);
	/* removed, its state file is kept while Undo may put it back */
	branches.run("remove", {int64_t{0}}, error);
	CHECK(branches.count.get() == 0 && branches.undoText.get() == "Undo Branch Removal");
	d.until([] { return false; }, 0.2);
	CHECK(filesNamed(".state").size() == 1);
	CHECK(branches.run("undo", {}, error).has_value() && branches.count.get() == 1 && branches.status.get() == "Branch Removal canceled");
	branches.run("remove", {int64_t{0}}, error);
	CHECK(branches.count.get() == 0);
	branches.run("create", {std::string("win")}, error);
	CHECK(d.until([&] { return branches.made.get() == 2; }, 30));
	/* a branch's own state file, by the name the list gives it */
	auto stateOf = [&](int64_t i) {
		std::string stem;
		fromValue(branches.rowLists()[0].model->cell(i, 4), stem);
		return stem;
	};
	CHECK(!stateOf(0).empty() && !filesNamed(".state").empty());
	const fs::path stateDir = filesNamed(".state").at(0).parent_path();
	CHECK(fs::exists(stateDir / (stateOf(0) + ".state")) && branches.status.get().find("its state kept") != std::string::npos);
	roll.run("removeMarker", {int64_t{20}}, error);
	auto spoil = [&] {
		roll.run("paint", {int64_t{0}, end - 1, int64_t{1}, false}, error);
		CHECK(d.until([&] { return session.frame.get() == end && session.greenEnd.get() == end; }, 30));
		d.until([] { return false; }, 0.1);
		CHECK(session.readDomain("RAM") != std::vector<uint8_t>(ram.begin(), ram.end()));
		CHECK(shown() != winPicture);
	};
	auto loadIt = [&](bool fromState) {
		const int64_t was = branches.loads.get();
		CHECK(branches.run("load", {int64_t{0}}, error).has_value());
		CHECK(d.until([&] { return branches.loads.get() > was && session.frame.get() == end; }, 30));
		d.until([] { return false; }, 0.1);
		CHECK(branches.loadedFromState.get() == fromState);
		/* a state load replays nothing: the states past where the movies
		 * part are not there again, as a replay would make them */
		CHECK(fromState ? session.greenEnd.get() < end : session.greenEnd.get() == end);
		CHECK(session.readDomain("RAM") == std::vector<uint8_t>(ram.begin(), ram.end()));
		CHECK(session.readDomain("VRAM") == std::vector<uint8_t>(vram.begin(), vram.end()));
		CHECK(shown() == winPicture);
	};
	spoil();
	loadIt(true);
	CHECK(roll.frameCount.get() == end && roll.markerCount.get() == 1 && roll.rowLists()[0].model->rowNote(20) == "in the branch");
	/* loaded from another frame, and played on: the session counts from
	 * the branch's frame */
	session.run("seek", {int64_t{5}}, error);
	CHECK(d.until([&] { return session.frame.get() == 5; }, 30));
	loadIt(true);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == end + 1; }, 30));
	d.until([] { return false; }, 0.1);
	CHECK(session.frame.get() == end + 1 && inputs.size() == end + 1);
	session.run("seek", {end}, error);
	CHECK(d.until([&] { return session.frame.get() == end; }, 30));
	CHECK(!branches.run("load", {int64_t{3}}, error) && error == "no branch 3");
	/* a person loading another branch over changes the current one does not
	 * hold: it is loaded, and the message after it says so (owner,
	 * 2026-10-28, issue 395: no question) */
	{
		auto loaded = [&](int64_t was) { return d.until([&] { return branches.loads.get() > was; }, 30); };
		const std::string warning = "did not hold the changes made since it was loaded or updated (Undo Branch Load brings them back)";
		auto said = [&](const std::string &what) { return branches.status.get().find(what) != std::string::npos; };
		CHECK(branches.run("create", {std::string("second")}, error).has_value());
		CHECK(d.until([&] { return branches.made.get() == 3; }, 30) && branches.current.get() == 1);
		/* the current branch again, then nothing changed since: nothing said */
		int64_t was = branches.loads.get();
		CHECK(branches.run("loadWithWarning", {int64_t{1}}, error).has_value() && loaded(was) && !said(warning));
		was = branches.loads.get();
		CHECK(branches.run("loadWithWarning", {int64_t{0}}, error).has_value() && loaded(was) && branches.current.get() == 0 && !said(warning));
		was = branches.loads.get();
		CHECK(branches.run("loadWithWarning", {int64_t{1}}, error).has_value() && loaded(was) && branches.current.get() == 1);
		/* an input changed: loaded all the same, branch 2 left as it was, and said */
		roll.run("toggle", {int64_t{3}, int64_t{0}}, error);
		was = branches.loads.get();
		CHECK(branches.run("loadWithWarning", {int64_t{0}}, error).has_value() && loaded(was) && branches.current.get() == 0);
		CHECK(said("; branch 2 " + warning) && branches.made.get() == 3);
		/* a marker of the person's counts too */
		roll.run("addMarker", {int64_t{7}, std::string("only here")}, error);
		was = branches.loads.get();
		CHECK(branches.run("loadWithWarning", {int64_t{1}}, error).has_value() && loaded(was) && said("; branch 1 " + warning));
		/* a script's load says nothing of it */
		roll.run("toggle", {int64_t{4}, int64_t{0}}, error);
		was = branches.loads.get();
		CHECK(branches.run("load", {int64_t{0}}, error).has_value() && loaded(was) && !said(warning));
		/* a removal taken back: the branch loaded is still the one it was,
		 * though it moved down and back up (review, 2026-10-26) */
		was = branches.loads.get();
		CHECK(branches.run("load", {int64_t{1}}, error).has_value() && loaded(was) && branches.current.get() == 1);
		branches.run("remove", {int64_t{0}}, error);
		CHECK(branches.current.get() == 0);
		CHECK(branches.run("undo", {}, error).has_value() && branches.count.get() == 2 && branches.current.get() == 1);
		was = branches.loads.get();
		/* several removed at once (picked in the list with Ctrl or Shift), and
		 * one Undo puts them all back in their places, the branch loaded
		 * still the one it was (issue 494) */
		CHECK(branches.run("create", {std::string("third")}, error).has_value());
		CHECK(d.until([&] { return branches.made.get() == 4; }, 30) && branches.count.get() == 3);
		const auto listed = branches.run("list", {}, error);
		was = branches.loads.get();
		CHECK(branches.run("load", {int64_t{1}}, error).has_value() && loaded(was) && branches.current.get() == 1);
		CHECK(branches.run("removeRows", {std::string("2,0")}, error).has_value() && branches.count.get() == 1 && branches.current.get() == 0);
		CHECK(branches.status.get() == "Branches removed: 2");
		CHECK(!branches.run("removeRows", {std::string("0,5")}, error) && error == "no branch 5" && branches.count.get() == 1);
		CHECK(branches.run("undo", {}, error).has_value() && branches.count.get() == 3 && branches.current.get() == 1);
		CHECK(branches.run("list", {}, error) == listed && branches.status.get() == "Branch Removal canceled");
		branches.run("removeRows", {std::string("2")}, error);
		CHECK(branches.count.get() == 2);
		was = branches.loads.get();
		CHECK(branches.run("load", {int64_t{0}}, error).has_value() && loaded(was) && branches.current.get() == 0);
		branches.run("remove", {int64_t{1}}, error);
		CHECK(branches.count.get() == 1 && branches.current.get() == 0);
		session.run("seek", {end}, error);
		CHECK(d.until([&] { return session.frame.get() == end; }, 30));
	}
	/* a state that does not fit is not loaded, and the branch is replayed
	 * to: a note naming another machine, then a state cut short */
	const fs::path stateFile = stateDir / (stateOf(0) + ".state"), noteFile = stateDir / (stateOf(0) + ".note");
	const std::string note = readFile(noteFile), state = readFile(stateFile);
	{
		std::string other = note;
		const size_t at = other.find("machine ");
		CHECK(at != std::string::npos);
		other.replace(at + 8, 16, "0123456789abcdef");
		std::ofstream(noteFile, std::ios::binary | std::ios::trunc) << other;
	}
	spoil();
	loadIt(false);
	std::ofstream(noteFile, std::ios::binary | std::ios::trunc) << note;
	std::ofstream(stateFile, std::ios::binary | std::ios::trunc) << state.substr(0, state.size() / 2);
	spoil();
	loadIt(false);
	CHECK(branches.status.get().find("its state could not be loaded") != std::string::npos);
	std::ofstream(stateFile, std::ios::binary | std::ios::trunc) << state;
	spoil();
	loadIt(true);
	/* Kept with the project, and found again by it. Saved under another name
	 * the project is a project of its own (owner, 2026-10-29): an id of its
	 * own, and a folder of its own that its branches' states come into, while
	 * the first file's folder keeps its own. What no branch has is cleared
	 * away from a project's folder when it opens, and from no other. */
	const fs::path firstFolder = stateFile.parent_path().parent_path();
	const std::string firstHistory = readFile(firstFolder / "history.bin");
	session.run("saveProject", {(dir / "branched.chimeraProject").string()}, error);
	CHECK(d.until([&] { return session.projectPath.get() == (dir / "branched.chimeraProject").string(); }, 20));
	json::Json branchedFile;
	std::string branchedWhy;
	CHECK(json::parse(projectPart(dir / "branched.chimeraProject", "project.json"), branchedFile, branchedWhy));
	const json::Json *idField = branchedFile.find("id");
	const std::string ownId = idField != nullptr ? idField->text : std::string();
	CHECK(!ownId.empty() && ownId != firstFolder.filename().string());
	const fs::path ownStates = cache / ownId / "branches";
	CHECK(readFile(ownStates / stateFile.filename()) == state && readFile(ownStates / noteFile.filename()) == note);
	/* A save writes no greenzone (owner, 2026-11-02): it is kept as the
	 * project closes - here, as it is opened again - and goes to the new
	 * folder, while the first file's folder keeps what it had */
	CHECK(!fs::exists(cache / ownId / "history.bin"));
	{
		std::ofstream(ownStates / "0123456789abcdef.state") << "left behind";
		std::ofstream(ownStates / "0123456789abcdef.note") << "left behind";
	}
	CHECK(openIt(dir / "branched.chimeraProject"));
	CHECK(fs::exists(cache / ownId / "history.bin"));
	CHECK(readFile(firstFolder / "history.bin") == firstHistory);
	CHECK(branches.count.get() == 1);
	auto filesIn = [&](const fs::path &folder, const char *extension) {
		std::vector<fs::path> found;
		for (const fs::path &f : filesNamed(extension))
			if (f.parent_path() == folder) found.push_back(f);
		return found;
	};
	CHECK(filesIn(ownStates, ".state") == std::vector<fs::path>{ownStates / stateFile.filename()});
	CHECK(filesIn(ownStates, ".note") == std::vector<fs::path>{ownStates / noteFile.filename()});
	CHECK(fs::exists(stateFile) && fs::exists(noteFile));
	std::string branchName;
	int64_t branchFrames = 0;
	fromValue(branches.rowLists()[0].model->cell(0, 0), branchName);
	fromValue(branches.rowLists()[0].model->cell(0, 3), branchFrames);
	CHECK(branchName == "win" && branchFrames == end);
	session.run("seek", {end}, error);
	CHECK(d.until([&] { return session.frame.get() == end; }, 30));
	spoil();
	loadIt(true);

	/* The greenzone is kept with the project as it closes, not by a save:
	 * it is there when the project opens again, and going to the end runs
	 * from its states rather than from the start. */
	const fs::path projectCache = cache / ownId, history = projectCache / "history.bin";
	const std::string branched = (dir / "branched.chimeraProject").string();
	/* played through from the start, so it holds the frames near the end */
	session.run("seek", {int64_t{0}}, error);
	CHECK(d.until([&] { return session.frame.get() == 0; }, 30));
	session.run("seek", {end}, error);
	CHECK(d.until([&] { return session.frame.get() == end; }, 30));
	const fs::file_time_type keptAt = fs::exists(history) ? fs::last_write_time(history) : fs::file_time_type{};
	session.run("saveProject", {std::string()}, error);
	CHECK(d.until([&] { return session.status.get().rfind("Saved " + branched, 0) == 0; }, 20));
	CHECK(fs::exists(history) && fs::last_write_time(history) == keptAt);
	/* what the branches said of one project is not left on the line of another (issue 648) */
	CHECK(!branches.status.get().empty());
	CHECK(openIt(branched));
	CHECK(d.until([&] { return branches.status.get().empty(); }, 20));
	/* the machine says it is open a moment before the project's session marks itself running */
	CHECK(d.until([&] { return fs::exists(history) && fs::exists(projectCache / "session.running"); }, 10));
	CHECK(d.until([&] { return session.greenEnd.get() > 0; }, 10));
	session.run("seek", {end}, error);
	CHECK(d.until([&] { return session.frame.get() == end; }, 30));
	d.until([] { return false; }, 0.1);
	CHECK(session.lastSeekFrames.get() < end / 2);
	CHECK(session.readDomain("RAM") == std::vector<uint8_t>(ram.begin(), ram.end()));
	/* a session that did not end keeps nothing it wrote: the mark it
	 * leaves while running is found, its greenzone is not loaded and goes */
	branches.status.set("Said in this project");
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	CHECK(d.until([&] { return branches.status.get().empty(); }, 20));
	CHECK(!fs::exists(projectCache / "session.running"));
	std::ofstream(projectCache / "session.running") << "a session that never ended";
	CHECK(openIt(branched));
	d.until([] { return false; }, 0.2);
	CHECK(session.greenEnd.get() == 0 && !fs::exists(history));
	session.run("seek", {end}, error);
	CHECK(d.until([&] { return session.frame.get() == end; }, 30));
	d.until([] { return false; }, 0.1);
	CHECK(session.lastSeekFrames.get() == end);
	CHECK(session.readDomain("RAM") == std::vector<uint8_t>(ram.begin(), ram.end()));

	/* Opened from another path - a file copied by hand, a moved one, a
	 * backup - the project keeps its id, but what its cache holds was made
	 * for the other file: the greenzone and the branches' states go, and the
	 * budgets stay. A cache that never said where its project was is left
	 * alone (user-decided, 2026-10-15). */
	session.run("saveProject", {std::string()}, error);
	CHECK(d.until([&] { return session.status.get().rfind("Saved " + branched, 0) == 0; }, 20));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	CHECK(fs::exists(history));
	CHECK(!filesIn(ownStates, ".state").empty());
	const std::string copied = (dir / "copied.chimeraProject").string();
	fs::copy_file(branched, copied, fs::copy_options::overwrite_existing);
	std::ofstream(projectCache / "budgets.json") << "{\"memoryMb\": 256}";
	CHECK(openIt(copied));
	d.until([] { return false; }, 0.2);
	CHECK(session.projectId.get() == ownId);
	CHECK(!fs::exists(history) && filesIn(ownStates, ".state").empty() && session.greenEnd.get() == 0);
	CHECK(fs::exists(projectCache / "budgets.json"));
	CHECK(readFile(projectCache / "about.json").find("copied.chimeraProject") != std::string::npos);
	session.run("seek", {end}, error);
	CHECK(d.until([&] { return session.frame.get() == end; }, 30));
	session.run("saveProject", {std::string()}, error);
	CHECK(d.until([&] { return session.status.get().rfind("Saved " + copied, 0) == 0; }, 20));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	CHECK(fs::exists(history));
	fs::remove(projectCache / "about.json");
	CHECK(openIt(branched));
	CHECK(d.until([&] { return session.greenEnd.get() > 0; }, 10));
	/* closed with an edit not saved: the states after the edit were made for
	 * input the project's file does not hold, and are not kept */
	{
		const int64_t at = 10;
		session.run("seek", {end}, error);
		CHECK(d.until([&] { return session.frame.get() == end; }, 30));
		CHECK(d.until([&] { return session.greenEnd.get() > at; }, 10));
		const auto fileHas = inputs.at(at);
		roll.run("toggle", {at, int64_t{4}}, error);
		CHECK(d.until([&] { return session.unsaved.get(); }, 10));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		CHECK(openIt(branched));
		d.until([] { return false; }, 0.2);
		CHECK(inputs.at(at) == fileHas && session.greenEnd.get() <= at);
	}
	fs::remove(projectCache / "budgets.json");

	/* opened with no package given: the installed core is found for it, and
	 * a cores folder without it says which core is missing */
	{
		const fs::path cores = dir / "Cores";
		fs::create_directories(cores);
		fs::copy_file(package, cores / "synth-box.chimeraCore");
		CoresViewModel installed(d);
		installed.set("coresFolder", (cores / "none").string(), error);
		session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
			[&installed] { return installed.firmwareFolders(); });
		session.run("openProject", {(dir / "p.chimeraProject").string()}, error);
		CHECK(d.until([&] { return session.status.get().find("No Synth core is installed") != std::string::npos; }, 20));
		installed.set("coresFolder", cores.string(), error);
		CHECK(installed.count.get() == 1);
		std::string coreName;
		fromValue(installed.rowLists()[0].model->cell(0, 0), coreName);
		CHECK(coreName == "Synth");
		const int64_t was = session.opens.get();
		session.run("openProject", {(dir / "p.chimeraProject").string()}, error);
		CHECK(d.until([&] { return session.opens.get() > was; }, 30));
		CHECK(session.coreName.get() == "Synth" && roll.frameCount.get() == end);
		session.setFinders({}, {});
		d.until([] { return false; }, 0.05);
	}

	/* a project whose file is not beside it waits, its files listed, as
	 * Chimera's resolution window has them: a wrong file is told apart by
	 * its hash, a folder scanned finds the right one under another name,
	 * and the next time it is found where it was, without asking */
	{
		const std::string project = (dir / "p.chimeraProject").string();
		/* the machine closed first: Windows moves no file one has open */
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		fs::create_directories(dir / "elsewhere");
		fs::rename(dir / "gridWalker.testrom", dir / "elsewhere" / "renamed.bin");
		/* another file: the game with a byte more, which the core still loads */
		{
			std::ofstream out(dir / "elsewhere" / "wrong.bin", std::ios::binary);
			out << readFile(dir / "elsewhere" / "renamed.bin") << '\0';
		}
		session.cacheFolder.set((dir / "cache").string());
		session.run("openProject", {project, std::string(package)}, error);
		CHECK(d.until([&] { return session.resolvingFiles.get() && session.projectFiles().size() == 1; }, 20));
		CHECK(!session.isOpen.get() && session.projectFiles()[0].name == "gridWalker.testrom" && session.projectFiles()[0].status == 1);
		CHECK(!session.run("openWithFiles", {}, error) && error == "a file is still not found");
		CHECK(session.run("locateProjectFile", {int64_t{0}, (dir / "elsewhere" / "wrong.bin").string()}, error).has_value());
		CHECK(d.until([&] { return session.projectFiles()[0].status == 2; }, 20));
		CHECK(session.run("scanForProjectFiles", {(dir / "elsewhere").string(), true}, error) == Value(int64_t{1}));
		CHECK(d.until([&] { return session.projectFiles()[0].status == 0; }, 20));
		const int64_t opened = session.opens.get();
		CHECK(session.run("openWithFiles", {}, error).has_value() && !session.resolvingFiles.get());
		CHECK(d.until([&] { return session.opens.get() > opened && session.isOpen.get(); }, 30));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		/* found where it was: no asking */
		const int64_t again = session.opens.get();
		session.run("openProject", {project, std::string(package)}, error);
		CHECK(d.until([&] { return session.opens.get() > again && session.isOpen.get(); }, 30));
		CHECK(!session.resolvingFiles.get());
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		/* gone altogether: it waits, and is left unopened when asked */
		fs::remove(dir / "elsewhere" / "renamed.bin");
		session.run("openProject", {project, std::string(package)}, error);
		CHECK(d.until([&] { return session.resolvingFiles.get(); }, 20));
		CHECK(session.run("cancelOpen", {}, error).has_value());
		CHECK(d.until([&] { return session.status.get() == "The project was not opened" && session.projectFiles().empty(); }, 20));
		CHECK(!session.isOpen.get() && !session.resolvingFiles.get());
		/* a file that is not the recorded one opens when asked to anyway (Chimera's Open Anyway) */
		session.run("openProject", {project, std::string(package)}, error);
		CHECK(d.until([&] { return session.resolvingFiles.get(); }, 20));
		session.run("locateProjectFile", {int64_t{0}, (dir / "elsewhere" / "wrong.bin").string()}, error);
		CHECK(d.until([&] { return session.projectFiles()[0].status == 2; }, 20));
		const int64_t anyway = session.opens.get();
		CHECK(session.run("openWithFiles", {}, error).has_value());
		CHECK(d.until([&] { return session.opens.get() > anyway && session.isOpen.get(); }, 30));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	removeTree(dir);
	return true;
}

/* A game made a project, as the New Project window makes one: reopened, it
 * has the same movie, its core, its machine and every setting that applies */
bool newProject(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-new-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	const fs::path project = dir / "walker.chimeraProject";
	openGame(session, package, (dir / "walker.testrom").string(), error, project, "down the corridor");
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	session.key("Down", true);
	for (int i = 0; i < 5; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 5; }, 20));
	session.key("Down", false);
	std::vector<Buttons> made(5);
	inputs.read(0, made);
	session.run("saveProject", {}, error);
	CHECK(d.until([&] { return session.status.get().rfind("Saved", 0) == 0; }, 20));
	const std::string text = projectText(project);
	/* no Platform header is written any more (issue 655) */
	CHECK(text.find("\"Platform\"") == std::string::npos && text.find("initFillByte") != std::string::npos &&
		text.find("walker.testrom") != std::string::npos && text.find("Synth") != std::string::npos);
	/* opened again in a new session (one machine at a time: the sandbox
	 * puts each at the same address) */
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	InputLog inputs2;
	SessionViewModel session2(d, inputs2);
	session2.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session2.isOpen.get() && session2.projectPath.get() == project.string(); }, 60));
	std::vector<Buttons> back(5);
	inputs2.read(0, back);
	CHECK(session2.projectTitle.get() == "down the corridor" && inputs2.size() == 5 && back == made);
	CHECK(made[0].any()); /* Down was held */
	/* closed before its folder goes: Windows removes no file a machine has open */
	session2.run("close", {}, error);
	CHECK(d.until([&] { return !session2.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* Themes: built in and from the folder, one chosen; files that do not read
 * are named, colours that are not colours left out */
void themes()
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-themes-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	std::ofstream(dir / "Sea.chimeraTheme.json") << R"({"name": "Sea", "author": "A", "description": "waves\nand more", "dark": true,
		"colors": {"WindowBackground": "#102030", "WindowText": "#E0E0E0", "Selection": "#3060A0", "Bogus": "blue"}})";
	std::ofstream(dir / "Broken.chimeraTheme.json") << R"({"colors": {}})";
	std::ofstream(dir / "Light.chimeraTheme.json") << R"({"name": "Light", "colors": {"WindowBackground": "#000000"}})";
	std::ofstream(dir / "notes.json") << "{}";
	ManualDispatcher d;
	ThemesViewModel t(d);
	std::string error;
	CHECK(t.addBuiltIn(R"({"name": "Light", "dark": false, "colors": {"WindowBackground": "system:Control", "WindowText": "#000000"}})", error));
	CHECK(t.addBuiltIn(R"({"name": "Dark", "dark": true, "colors": {"WindowBackground": "#202020"}})", error));
	CHECK(!t.addBuiltIn(R"({"name": "", "colors": {}})", error) && error == "it has no name");
	t.folder.set(dir.string());
	/* the built-ins, then the folder's in name order; a file's theme by a
	 * built-in's name stays the built-in */
	CHECK(t.count.get() == 3);
	RowModel &rows = *t.rowLists()[0].model;
	std::string name, desc;
	fromValue(rows.cell(2, 0), name);
	fromValue(rows.cell(2, 2), desc);
	CHECK(name == "Sea" && desc == "waves and more");
	/* Chimera's line, and why a file would not load */
	CHECK(t.status.get() == "3 themes; files are read from " + dir.string() + ". 1 file would not load - why?" &&
		  t.failures.get() == "Broken.chimeraTheme.json: it has no name");
	/* Dark at first, as Chimera's default */
	CHECK(t.current.get() == "Dark" && t.dark.get() && t.colors.get().find("#202020") != std::string::npos);
	CHECK(t.run("choose", {std::string("Sea")}, error).has_value());
	CHECK(t.colors.get().find("#102030") != std::string::npos && t.colors.get().find("Bogus") == std::string::npos && t.dark.get());
	t.run("choose", {std::string("Light")}, error);
	CHECK(t.colors.get().find("system:Control") != std::string::npos && t.colors.get().find("#000000") != std::string::npos && !t.dark.get());
	CHECK(!t.run("choose", {std::string("Nope")}, error) && error == "no theme called Nope");
	/* the files after the built-ins by their themes' names, not their file names */
	std::ofstream(dir / "zz.chimeraTheme.json") << R"({"name": "Aqua", "colors": {"WindowBackground": "#00FFFF"}})";
	t.run("refresh", {}, error);
	CHECK(t.names.get() == "[\"Light\", \"Dark\", \"Aqua\", \"Sea\"]");
	/* a theme that is not on, for a preview, and what it says of itself */
	CHECK(t.run("colorsOf", {std::string("Sea")}, error) == Value(std::string("{\"WindowBackground\": \"#102030\", \"WindowText\": \"#E0E0E0\", \"Selection\": \"#3060A0\"}")));
	CHECK(t.run("about", {std::string("Sea")}, error) ==
		  Value(std::string("{\"name\": \"Sea\", \"about\": \"waves / and more\", \"author\": \"A\", \"origin\": \"Sea.chimeraTheme.json\", \"builtIn\": false, \"dark\": true}")));
	/* Write a Copy to Edit: a file of its own, never over one there, read back as a theme */
	std::string made;
	CHECK(fromValue(t.run("writeCopy", {std::string("Sea")}, error).value_or(Value()), made) && made == "Sea copy");
	CHECK(fs::exists(dir / "Sea copy.chimeraTheme.json") && t.status.get().rfind("Written to ", 0) == 0);
	CHECK(fromValue(t.run("writeCopy", {std::string("Sea")}, error).value_or(Value()), made) && made == "Sea copy 2");
	CHECK(t.run("colorsOf", {std::string("Sea copy 2")}, error) == t.run("colorsOf", {std::string("Sea")}, error));
	/* a built-in's, with the desktop's colours the window painted */
	CHECK(fromValue(t.run("writeCopy", {std::string("Light"), std::string(R"({"WindowBackground": "#F0F0F0", "WindowText": "#000000"})")}, error).value_or(Value()), made) &&
		  made == "Light copy" && t.run("colorsOf", {std::string("Light copy")}, error) == Value(std::string("{\"WindowBackground\": \"#F0F0F0\", \"WindowText\": \"#000000\"}")));
	removeTree(dir);
}

/* Values written as Chimera's RAM Watch writes them (the whole range was
 * compared once; these few keep it so) */
void watchValues()
{
	using watch::Display;
	using watch::format;
	CHECK(format(0x80, 1, Display::Unsigned) == "128" && format(0x80, 1, Display::Signed) == "-128");
	CHECK(format(0x0A, 1, Display::Hex) == "0A" && format(0xA5, 1, Display::Binary) == "1010 0101");
	CHECK(format(0xABCD, 2, Display::Binary) == "1010 1011 1100 1101" && format(0xFFFF, 2, Display::Signed) == "-1");
	CHECK(format(0x0008, 2, Display::Fixed12_4) == "0.5000" && format(0xFFF8, 2, Display::Fixed12_4) == "-0.5000");
	CHECK(format(0x0000, 2, Display::Fixed12_4) == "0.0000" && format(0x1234, 2, Display::Hex) == "1234");
	CHECK(format(0xFFFFF000, 4, Display::Fixed20_12) == "-1" && format(0x00000800, 4, Display::Fixed20_12) == "0.5");
	CHECK(format(1, 4, Display::Fixed16_16) == "0.000015" && format(0xFFFFFFFF, 4, Display::Fixed16_16) == "-0.000015");
	CHECK(format(0x00000080, 4, Display::Fixed16_16) == "0.001953");
	CHECK(format(0x3DCCCCCD, 4, Display::Float) == "0.1" && format(0x4CBEBC20, 4, Display::Float) == "100000000");
	CHECK(format(0x4E6E6B28, 4, Display::Float) == "1E+09" && format(0x3727C5AC, 4, Display::Float) == "1E-05");
	CHECK(format(0x38D1B717, 4, Display::Float) == "0.0001" && format(0x80000000, 4, Display::Float) == "-0");
	CHECK(format(0x7F800000, 4, Display::Float) == "Infinity" && format(0x7FC00000, 4, Display::Float) == "NaN");
	CHECK(format(0x7F7FFFFF, 4, Display::Float) == "3.4028235E+38" && format(0x00000001, 4, Display::Float) == "1E-45");
	CHECK(format(0x12345678, 4, Display::Hex) == "12345678" && format(0x80000000, 4, Display::Signed) == "-2147483648");
	CHECK(watch::addressDigits(0xFF) == 2 && watch::addressDigits(0x100) == 4 && watch::addressDigits(0x10000) == 6);
	CHECK(watch::fits(2, Display::Fixed12_4) && !watch::fits(1, Display::Float) && !watch::fits(4, Display::Fixed12_4));
	/* 8 bytes (issue 474): unsigned, signed and hex whole, and a double as the shortest digits that read back */
	CHECK(format(0xFFFFFFFFFFFFFFFFull, 8, Display::Unsigned) == "18446744073709551615" && format(0xFFFFFFFFFFFFFFFFull, 8, Display::Signed) == "-1");
	CHECK(format(0x0123456789ABCDEFull, 8, Display::Hex) == "0123456789ABCDEF" && format(0x407B800000000000ull, 8, Display::Double) == "440");
	CHECK(format(0x3FB999999999999Aull, 8, Display::Double) == "0.1" && format(0x7FF0000000000000ull, 8, Display::Double) == "Infinity");
	CHECK(watch::fits(8, Display::Double) && !watch::fits(8, Display::Float) && !watch::fits(4, Display::Double) && !watch::fits(8, Display::Binary));
	CHECK(watch::sizeLetter(8) == 'q' && watch::sizeFromLetter('q') == 8 && watch::displayLetter(Display::Double) == 'F');
	/* and typed back, as Chimera's value boxes read them */
	uint64_t v = 0;
	CHECK(watch::parse("18446744073709551615", Display::Unsigned, v, 8) && v == 0xFFFFFFFFFFFFFFFFull && !watch::parse("18446744073709551616", Display::Unsigned, v, 8));
	CHECK(watch::parse("-9223372036854775808", Display::Signed, v, 8) && v == 0x8000000000000000ull && watch::parse("-1", Display::Signed, v, 8) && v == ~0ull);
	CHECK(watch::parse("FFFFFFFFFFFFFFFF", Display::Hex, v, 8) && v == ~0ull && !watch::parse("1FFFFFFFFFFFFFFFF", Display::Hex, v, 8));
	CHECK(watch::parse("440", Display::Double, v, 8) && v == 0x407B800000000000ull && watch::parse("4294967296", Display::Unsigned, v, 8) && v == 0x100000000ull);
	CHECK(watch::parse("FF", Display::Hex, v) && v == 0xFF && watch::parse(" 7fffffff ", Display::Hex, v) && v == 0x7FFFFFFF);
	CHECK(!watch::parse("0x10", Display::Hex, v) && !watch::parse("123456789", Display::Hex, v) && !watch::parse("-1", Display::Hex, v));
	CHECK(watch::parse("-1", Display::Signed, v) && v == 0xFFFFFFFF && !watch::parse("2147483648", Display::Signed, v));
	CHECK(watch::parse("4294967295", Display::Unsigned, v) && v == 0xFFFFFFFF && !watch::parse("4294967296", Display::Unsigned, v));
	CHECK(watch::parse("10100101", Display::Binary, v) && v == 0xA5 && !watch::parse("1010 0101", Display::Binary, v));
	CHECK(watch::parse("0.5", Display::Fixed12_4, v) && v == 8 && watch::parse("1.99", Display::Fixed12_4, v) && v == 31);
	CHECK(watch::parse("-0.5", Display::Fixed20_12, v) && v == 0xFFFFF800 && watch::parse("1", Display::Fixed16_16, v) && v == 0x10000);
	CHECK(watch::parse("0.1", Display::Float, v) && v == 0x3DCCCCCD && !watch::parse("1e40", Display::Float, v));
	CHECK(!watch::parse("", Display::Unsigned, v) && !watch::parse("abc", Display::Unsigned, v) && watch::parse(" 12 ", Display::Unsigned, v) && v == 12);
}

/* RAM Watch: values read after every frame, the previous value and the
 * changes counted three ways, and Chimera's .wch files both ways */
/* A core's own Lua functions (issue 711, user-decided 2026-12-02): the
 * session lists what the synthetic core's package declares, and Lua's core
 * table calls them by name, each argument made what the declaration says,
 * several values returned of every type; a refusal, an argument of another
 * type, one left out, a request bigger than the core takes and an answer
 * that is not what the declaration says are errors, and the machine goes on.
 * A function that changes the machine drops the states after the frame, as
 * a memory write does; one that only reads leaves them. Closed, the table is
 * empty. The functions list shows them in the package's words. */
bool coreFunctions(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	LuaBridge lua;
	LuaConsoleViewModel console(d, lua);
	lua.add(session);
	lua.add(console);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	auto text = [&](const char *command) {
		std::string out;
		fromValue(session.run(command, {}, error).value_or(Value()), out);
		return out;
	};
	CHECK(text("coreFunctionNames") == "read_stirred\nset_ram\nmixed\nrefuse\nhang\nbad_answer\ndirty_read\n");
	const std::string list = text("coreFunctions");
	CHECK(list.find(R"({"name":"read_stirred","help":"Reads Bus as the bus reads it, without changing the machine","args":[{"name":"address","type":"int","help":"Where it starts","optional":false})") != std::string::npos);
	CHECK(list.find(R"("writes":false,"example":[4096,16]})") != std::string::npos && list.find(R"("name":"set_ram")") != std::string::npos);
	/* Lua, as an agent's run_lua runs it: what it returned, as JSON */
	auto lu = [&](const std::string &code) {
		std::string results, why;
		if (!lua.runForAgent(code, "", results, why)) results = "error: " + why;
		return results;
	};
	CHECK(lu("local t = {} for n in pairs(core) do t[#t + 1] = n end return table.concat(t, ',')")
		== R"(["bad_answer,dirty_read,hang,mixed,read_stirred,refuse,set_ram"])");
	CHECK(lu("return core.nope == nil, type(core.mixed)") == R"([true, "function"])");
	/* one value of each type; a whole number given as 4.0 is taken, 4.5 is not */
	CHECK(lu("local a, b, c, t, e = core.mixed(3, 'n=') return a, math.type(a), b, c, t, #e, e:byte(1), e:byte(4)")
		== R"([6, "integer", 1.5, true, "n=3", 4, 3, 255])");
	CHECK(lu("return (core.mixed(4.0)), select('#', core.mixed(4))") == "[8, 5]");
	/* the error is the script's line's */
	CHECK(lu("local ok, e = pcall(function() local a = core.mixed(4.5) return a end) return ok, e:find('mixed', 1, true) ~= nil, "
			 "e:find('input:1:', 1, true) == 1") == "[false, true, true]");
	/* what it reads is what the domain reads; nil past the bus's end */
	CHECK(lu("return core.read_stirred(4096, 16) == memory.read_bytes_as_binary_string(4096, 16, 'Bus'), #core.read_stirred(4096, 16)") == "[true, 16]");
	CHECK(lu("return core.read_stirred(0x30000 - 4, 8) == nil") == "[true]");
	/* refused, in the package's words; too few, too many, another type */
	CHECK(lu("local ok, e = pcall(core.refuse, 7) return ok, e:find('Refused, as asked, with 7', 1, true) ~= nil") == "[false, true]");
	CHECK(lu("local ok, e = pcall(core.read_stirred, 1) return ok, e:find('was not given', 1, true) ~= nil") == "[false, true]");
	CHECK(lu("local ok, e = pcall(core.read_stirred, 1, 2, 3) return ok, e:find('too many arguments', 1, true) ~= nil") == "[false, true]");
	CHECK(lu("local ok, e = pcall(core.set_ram, 'x', 'y') return ok, e:find('must be of type int', 1, true) ~= nil") == "[false, true]");
	CHECK(lu("local ok, e = pcall(core.refuse, {}) return ok") == "[false]");
	/* more than the core's buffer takes; answers outside its memory, too long, of another type */
	CHECK(lu("local ok, e = pcall(core.set_ram, 0, string.rep('a', 70000)) return ok, e:find('more than the core takes', 1, true) ~= nil") == "[false, true]");
	CHECK(lu("local ok, e = pcall(core.bad_answer, 1) return ok, e:find('as its package says', 1, true) ~= nil") == "[false, true]");
	CHECK(lu("local ok, e = pcall(core.bad_answer, 2) return ok, e:find('was too big', 1, true) ~= nil") == "[false, true]");
	CHECK(lu("local ok, e = pcall(core.bad_answer, 3) return ok, e:find('as its package says', 1, true) ~= nil") == "[false, true]");
	CHECK(lu("return core.bad_answer(0), (core.mixed(1))") == "[1, 2]");
	CHECK(session.isOpen.get() && session.stoppedAt.get() < 0);
	/* the stored states: after a function that only reads, the history
	 * still reaches frame 8 and the machine is the movie's; one that changes
	 * the machine drops what is after its frame and is recorded as a change
	 * on that frame (ce_session_changed_at), as a memory write is */
	int64_t frame = 0;
	for (; frame < 8; frame++)
	{
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == frame + 1; }, 20));
	}
	session.run("seek", {int64_t{2}}, error);
	CHECK(d.until([&] { return session.frame.get() == 2 && session.seekingTo.get() < 0; }, 20));
	CHECK(d.until([&] { return session.greenEnd.get() == 8; }, 5));
	/* the first frame the machine was changed outside its movie: none yet -
	 * every call so far only read, or was refused before the core was asked */
	auto changedAt = [&] {
		int64_t at = -2;
		session.onMachineWait([&](ce_session *s) { at = ce_session_changed_at(s); });
		return at;
	};
	CHECK(changedAt() == -1);
	CHECK(lu("return #core.read_stirred(0, 64), (core.mixed(2))") == "[64, 4]");
	d.until([] { return false; }, 0.1); /* any report lands */
	CHECK(session.greenEnd.get() == 8 && changedAt() == -1);
	const std::vector<uint8_t> ramBefore = session.readDomain("RAM");
	CHECK(lu("return core.set_ram(0xE00, '\\1\\2') == memory.read_bytes_as_binary_string(0xE00, 2, 'RAM')") == "[false]");
	const std::vector<uint8_t> ramAfter = session.readDomain("RAM");
	CHECK(ramAfter.size() == 4096 && ramAfter[0xE00] == 1 && ramAfter[0xE01] == 2);
	CHECK(d.until([&] { return session.greenEnd.get() == 2; }, 5));
	/* and the session records the change on its frame, as for a memory write */
	CHECK(changedAt() == 2);
	CHECK(lu(std::string("return core.set_ram(0xE00, string.char(") + std::to_string(ramBefore[0xE00]) + ", " + std::to_string(ramBefore[0xE01]) +
			  ")) == '\\1\\2'") == "[true]");
	/* the Lua Functions List: in the package's words, the example a call */
	std::string functions;
	fromValue(console.run("functionsList", {}, error).value_or(Value()), functions);
	CHECK(functions.find(R"x({"returns": "bytes", "library": "core", "name": "read_stirred", "params": "(int address, int length)", "description": "Reads Bus as the bus reads it, without changing the machine", "example": "core.read_stirred(4096, 16)", "deprecated": false, "unavailable": false})x") != std::string::npos);
	CHECK(functions.find(R"x("returns": "int, number, bool, text, bytes", "library": "core", "name": "mixed", "params": "(int n, [text label])")x") != std::string::npos);
	CHECK(functions.find(R"x("returns": "void", "library": "core", "name": "hang", "params": "()")x") != std::string::npos);
	/* closed: no function of a core */
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	CHECK(lu("local n = 0 for _ in pairs(core) do n = n + 1 end return n, core.mixed == nil") == "[0, true]");
	return true;
}

bool ramWatch(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-watch-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	RamWatchViewModel watches(d, session);
	std::string error;
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get() && !watches.domains.get().empty(); }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	const std::string firstDomain = watches.domains.get().substr(0, watches.domains.get().find(','));
	CHECK(("," + watches.domains.get() + ",").find(",RAM,") != std::string::npos);
	/* a byte the game changes from one frame to the next */
	session.key("Down", true);
	int64_t frame = 0;
	auto step = [&] {
		session.run("frameAdvance", {}, error);
		frame++;
		CHECK(d.until([&] { return session.frame.get() == frame; }, 20));
	};
	step();
	std::vector<uint8_t> before = session.readDomain("RAM");
	step();
	std::vector<uint8_t> now = session.readDomain("RAM");
	const int64_t ramSize = static_cast<int64_t>(now.size());
	int64_t at = -1;
	for (int64_t i = 0; i + 4 <= ramSize && at < 0; i++)
		if (before[static_cast<size_t>(i)] != now[static_cast<size_t>(i)]) at = i;
	CHECK(at >= 0);
	if (at < 0) return false;
	const int64_t a2 = at & ~int64_t{1}, a4 = at & ~int64_t{3};
	CHECK(watches.run("add", {std::string("RAM"), at, int64_t{1}, int64_t{0}, false, std::string("changing byte")}, error).has_value());
	watches.run("add", {std::string("RAM"), a2, int64_t{2}, int64_t{2}, false, std::string("word, little end first")}, error);
	watches.run("add", {std::string("RAM"), a2, int64_t{2}, int64_t{2}, true, std::string("word, big end first")}, error);
	watches.run("add", {std::string("RAM"), a4, int64_t{4}, int64_t{3}, false, std::string("bits")}, error);
	watches.run("addSeparator", {std::string("below")}, error);
	watches.run("add", {std::string("RAM"), ramSize - 1, int64_t{2}, int64_t{0}, false, std::string("past the end")}, error);
	watches.run("add", {std::string("RAM"), a4, int64_t{4}, int64_t{7}, false, std::string("as a float")}, error);
	CHECK(!watches.run("add", {std::string("RAM"), at, int64_t{1}, int64_t{7}, false, std::string("")}, error));
	CHECK(!watches.run("add", {std::string("RAM"), at, int64_t{3}, int64_t{0}, false, std::string("")}, error));
	CHECK(watches.count.get() == 7 && watches.changed.get());
	auto text = [&](int64_t row, int32_t column) {
		std::string t;
		fromValue(watches.rowLists()[0].model->cell(row, column), t);
		return t;
	};
	auto number = [&](int64_t row, int32_t column) {
		int64_t n = -1;
		fromValue(watches.rowLists()[0].model->cell(row, column), n);
		return n;
	};
	auto shownAs = [&](const std::vector<uint8_t> &r) {
		const size_t i = static_cast<size_t>(at), w = static_cast<size_t>(a2), q = static_cast<size_t>(a4);
		const uint32_t little = r[w] | (r[w + 1] << 8), big = (r[w] << 8) | r[w + 1];
		const uint32_t dword = r[q] | (r[q + 1] << 8) | (r[q + 2] << 16) | (static_cast<uint32_t>(r[q + 3]) << 24);
		return text(0, 1) == std::to_string(r[i]) && text(1, 1) == watch::format(little, 2, watch::Display::Hex) &&
			   text(2, 1) == watch::format(big, 2, watch::Display::Hex) && text(3, 1) == watch::format(dword, 4, watch::Display::Binary) &&
			   text(6, 1) == watch::format(dword, 4, watch::Display::Float);
	};
	CHECK(d.until([&] { return shownAs(now); }, 10));
	CHECK(text(5, 1) == "-" && text(5, 4) == "-" && text(4, 6) == "below" && text(4, 1).empty());
	CHECK(text(0, 0) == watch::hex(at, watch::addressDigits(ramSize - 1)) && text(0, 5) == "RAM" && text(1, 8) == "Hex");
	CHECK(text(0, 2) == text(0, 1) && number(0, 3) == 0);
	/* the last frame's value as the previous one: every frame that moves it is a change */
	int64_t changes = 0;
	uint8_t value = now[static_cast<size_t>(at)], previous = value;
	for (int k = 0; k < 6; k++)
	{
		step();
		now = session.readDomain("RAM");
		previous = value;
		value = now[static_cast<size_t>(at)];
		if (value != previous) changes++;
		CHECK(d.until([&] { return shownAs(now) && text(0, 2) == std::to_string(previous) && number(0, 3) == changes; }, 10));
	}
	const int64_t diff = static_cast<int64_t>(value) - previous;
	CHECK(text(0, 4) == (diff > 0 ? "+" : "") + std::to_string(diff));
	/* the value before the last change */
	watches.set("previousType", int64_t{3}, error);
	uint8_t beforeChange = previous;
	for (int k = 0; k < 6; k++)
	{
		step();
		now = session.readDomain("RAM");
		const uint8_t read = now[static_cast<size_t>(at)];
		if (read != value)
		{
			beforeChange = value;
			value = read;
			changes++;
		}
		CHECK(d.until([&] { return shownAs(now) && text(0, 2) == std::to_string(beforeChange) && number(0, 3) == changes; }, 10));
	}
	/* the first value seen: nothing moves it, nothing is counted */
	watches.set("previousType", int64_t{0}, error);
	const std::string kept = text(0, 2);
	for (int k = 0; k < 3; k++)
	{
		step();
		now = session.readDomain("RAM");
		CHECK(d.until([&] { return shownAs(now) && text(0, 2) == kept && number(0, 3) == changes; }, 10));
	}
	watches.run("clearChangeCounts", {}, error);
	CHECK(number(0, 3) == 0);

	/* saved as Chimera saves it */
	watches.run("setOnScreen", {int64_t{0}, true}, error);
	watches.run("setOnScreen", {int64_t{6}, true}, error);
	CHECK(!watches.run("setOnScreen", {int64_t{4}, true}, error));
	/* shown over the picture, "note: value", in the list's order */
	CHECK(d.until([&] {
		return watches.onScreenText.get() == "changing byte: " + text(0, 1) + "\nas a float: " + text(6, 1);
	}, 10));
	watches.set("showOnScreen", false, error);
	CHECK(watches.onScreenText.get().empty());
	watches.set("showOnScreen", true, error);
	CHECK(watches.onScreenText.get().rfind("changing byte: ", 0) == 0);
	step();
	now = session.readDomain("RAM");
	CHECK(d.until([&] { return watches.onScreenText.get().rfind("changing byte: " + std::to_string(now[static_cast<size_t>(at)]) + "\n", 0) == 0; }, 10));
	const fs::path file = dir / "w.wch";
	CHECK(watches.run("save", {file.string()}, error).has_value() && !watches.changed.get() && watches.path.get() == file.string());
	const std::string saved = readFile(file);
#ifdef _WIN32
	const std::string nl = "\r\n";
#else
	const std::string nl = "\n";
#endif
	const std::string digits = watch::hex(at, watch::addressDigits(ramSize));
	CHECK(saved.rfind(digits + "\tb\tu\t0\tRAM\tchanging byte" + nl, 0) == 0);
	CHECK(saved.find("SystemID") == std::string::npos);
	CHECK(saved.find(nl + "0\tS\t_\t1\t\tbelow" + nl) != std::string::npos);
	CHECK(saved.find(watch::hex(a2, watch::addressDigits(ramSize)) + "\tw\th\t1\tRAM\tword, big end first" + nl) != std::string::npos);
	CHECK(saved.size() > 2 * nl.size() && saved.substr(saved.size() - (nl.size() + 12 + nl.size())) == "OnScreen\t0,6" + nl + nl);
	/* and read back */
	watches.run("newList", {}, error);
	CHECK(watches.count.get() == 0 && watches.path.get().empty());
	CHECK(watches.run("open", {file.string()}, error).has_value());
	CHECK(watches.count.get() == 7 && !watches.changed.get());
	CHECK(text(0, 6) == "changing byte" && number(0, 7) == 1 && text(2, 8) == "Hex" && text(4, 6) == "below");
	bool on0 = false, on1 = true, on6 = false;
	fromValue(watches.rowLists()[0].model->cell(0, 9), on0);
	fromValue(watches.rowLists()[0].model->cell(1, 9), on1);
	fromValue(watches.rowLists()[0].model->cell(6, 9), on6);
	CHECK(on0 && !on1 && on6);
	CHECK(d.until([&] { return shownAs(now); }, 10));
	/* opened with another: appended, and the list has changed */
	CHECK(watches.run("open", {file.string(), true}, error).has_value() && watches.count.get() == 14 && watches.changed.get());
	/* another emulator's file (a count first, a place before each line, no
	 * domain), a domain this machine lacks, and a game property, which is
	 * kept as it was */
	{
		std::ofstream(dir / "other.wch", std::ios::binary) << "2\r\n00001\t0010\tw\th\t1\tfrom elsewhere\r\n00002\t0020\tb\tu\t0\tsecond\r\n";
		CHECK(watches.run("open", {(dir / "other.wch").string()}, error).has_value() && watches.count.get() == 2);
		CHECK(text(0, 0) == watch::hex(0x10, watch::addressDigits(ramSize - 1)) && text(0, 5) == firstDomain && text(0, 6) == "from elsewhere");
		CHECK(number(0, 7) == 2 && text(0, 8) == "Hex" && text(1, 6) == "second");
		std::ofstream(dir / "odd.wch", std::ios::binary)
			<< "SystemID Synth\n0010\tb\tu\t0\tNowhere\tlost domain\n0\tp\t_\t0\t\tplayer x\nOnScreen\t1\n";
		CHECK(watches.run("open", {(dir / "odd.wch").string()}, error).has_value() && watches.count.get() == 2);
		/* the game has no "player x": it reads as nothing, and is saved as it was */
		CHECK(text(0, 5) == firstDomain && text(1, 6) == "player x" && text(1, 8) == "Game property" && text(1, 1) == "-");
		CHECK(watches.run("save", {(dir / "odd-saved.wch").string()}, error).has_value());
		CHECK(readFile(dir / "odd-saved.wch").find(nl + "0\tp\t_\t0\t\tplayer x" + nl) != std::string::npos);
		CHECK(readFile(dir / "odd-saved.wch").find("OnScreen\t1" + nl) != std::string::npos);
	}
	CHECK(!watches.run("open", {(dir / "missing.wch").string()}, error) && error.find("cannot read") != std::string::npos);
	/* Chimera's RAM Watch works on the rows picked: split, edit, duplicate,
	 * poke, copy and paste, move, purge, sort; the warning for addresses past
	 * the end; the status line */
	{
		auto addr = [&](int64_t n) { return watch::hex(n, watch::addressDigits(ramSize - 1)); };
		auto picked = [&](int64_t row) { return watches.rowLists()[0].model->cell(row, 11) == Value(true); };
#ifdef _WIN32
		const std::string nl = "\r\n";
#else
		const std::string nl = "\n";
#endif
		watches.run("newList", {}, error);
		CHECK(watches.status.get().empty() && watches.countText.get() == "0 watches");
		watches.run("add", {std::string("RAM"), int64_t{0x40}, int64_t{4}, int64_t{2}, true, std::string("dword")}, error);
		watches.run("add", {std::string("RAM"), int64_t{0x50}, int64_t{1}, int64_t{0}, false, std::string("byte")}, error);
		watches.run("addSeparator", {std::string("sep")}, error);
		watches.run("add", {std::string("RAM"), ramSize + 4, int64_t{2}, int64_t{0}, false, std::string("past")}, error);
		CHECK(watches.countText.get() == "3 watches" && watches.invalidCount.get() == 1 && watches.rowLists()[0].model->cell(3, 12) == Value(true));
		/* a double word in hex split into two words, the lower address first when big end first */
		watches.run("select", {int64_t{0}, std::string("only")}, error);
		CHECK(watches.selectedCount.get() == 1 && watches.canSplit.get() && watches.canPoke.get() && picked(0) && !picked(1));
		CHECK(watches.run("splitSelected", {}, error) == Value(true));
		CHECK(text(0, 0) == addr(0x40) && text(1, 0) == addr(0x42) && number(0, 7) == 2 && number(1, 7) == 2 && text(1, 10) == "2hB");
		/* a byte in unsigned cannot be */
		watches.run("select", {int64_t{2}, std::string("only")}, error);
		CHECK(!watches.canSplit.get());
		/* edited: a word, unsigned, at another address, with its note */
		CHECK(watches.run("editSelected", {int64_t{2}, int64_t{0}, int64_t{0}, std::string("51"), std::string("word now")}, error).has_value());
		CHECK(text(2, 0) == addr(0x51) && number(2, 7) == 2 && text(2, 6) == "word now" && text(2, 10) == "2uL");
		/* duplicated, changed as the editor says, after the last row picked */
		watches.run("duplicateSelected", {int64_t{1}, int64_t{2}, int64_t{1}, std::string(""), std::string("copy")}, error);
		CHECK(watches.count.get() == 6 && text(3, 6) == "copy" && text(3, 10) == "1hB" && text(3, 0) == addr(0x51) && text(2, 6) == "word now");
		/* poked into memory, as the display reads it; text it cannot read refused */
		watches.run("select", {int64_t{3}, std::string("only")}, error);
		const std::string info = std::get<std::string>(*watches.run("pokeInfo", {}, error));
		CHECK(info.find("\"addresses\": \"" + addr(0x51) + "\"") != std::string::npos && info.find("\"size\": \"Byte\"") != std::string::npos &&
			info.find("\"display\": \"Hex\"") != std::string::npos && info.find("\"mixed\": false") != std::string::npos);
		CHECK(watches.run("pokeSelected", {std::string("A5")}, error) == Value(true) && session.readDomain("RAM")[0x51] == 0xA5);
		CHECK(!watches.run("pokeSelected", {std::string("XYZ")}, error) && error == "An error occurred when writing Value.");
		/* copied as .wch lines and pasted back at the end */
		watches.run("select", {int64_t{0}, std::string("only")}, error);
		watches.run("select", {int64_t{1}, std::string("range")}, error);
		const std::string copied = std::get<std::string>(*watches.run("copySelected", {}, error));
		CHECK(copied == addr(0x40) + "\tw\th\t1\tRAM\tdword" + nl + addr(0x42) + "\tw\th\t1\tRAM\tdword" + nl);
		CHECK(watches.run("paste", {copied}, error) == Value(int64_t{2}) && watches.count.get() == 8 && text(6, 0) == addr(0x40) && text(7, 0) == addr(0x42));
		/* moved to the top, the bottom, up a row, kept picked */
		watches.run("select", {int64_t{5}, std::string("only")}, error);
		watches.run("moveSelected", {std::string("top")}, error);
		CHECK(text(0, 6) == "past" && picked(0));
		watches.run("moveSelected", {std::string("bottom")}, error);
		CHECK(text(7, 6) == "past" && picked(7));
		watches.run("moveSelected", {std::string("up")}, error);
		CHECK(text(6, 6) == "past" && picked(6));
		/* the same domain, address and size twice: the later goes */
		CHECK(watches.run("purgeDuplicates", {}, error) == Value(true) && watches.count.get() == 6);
		/* the warning clicked: the ones past the end go */
		CHECK(watches.invalidCount.get() == 1);
		watches.run("removeInvalid", {}, error);
		CHECK(watches.count.get() == 5 && watches.invalidCount.get() == 0);
		/* sorted between separators by address (then size), then the other way round */
		watches.run("sort", {std::string("Address")}, error);
		CHECK(text(2, 6) == "copy" && text(3, 6) == "word now" && text(4, 6) == "sep");
		watches.run("sort", {std::string("Address")}, error);
		CHECK(text(0, 6) == "word now" && text(1, 6) == "copy" && text(3, 0) == addr(0x40));
		/* the editor starts from what is picked: one, or several that differ */
		watches.run("select", {int64_t{0}, std::string("only")}, error);
		const std::string one = std::get<std::string>(*watches.run("editInfo", {std::string("edit")}, error));
		CHECK(one.find("\"size\": 2") != std::string::npos && one.find("\"many\": false") != std::string::npos &&
			one.find("\"note\": \"word now\"") != std::string::npos && one.find("\"bigEndian\": 0") != std::string::npos);
		watches.run("selectAll", {}, error);
		const std::string many = std::get<std::string>(*watches.run("editInfo", {std::string("edit")}, error));
		CHECK(many.find("\"many\": true") != std::string::npos && many.find("\"bigEndian\": 2") != std::string::npos &&
			many.find("\"sizesDiffer\": true") != std::string::npos);
		/* a separator's text */
		watches.run("select", {int64_t{4}, std::string("only")}, error);
		watches.run("editSeparators", {std::string("renamed")}, error);
		CHECK(text(4, 6) == "renamed" && watches.rowLists()[0].model->cell(4, 13) == Value(true));
		/* the status line, as Chimera's: saved, then changed */
		const std::filesystem::path pickedFile = dir / "picked.wch";
		watches.run("save", {pickedFile.string()}, error);
		CHECK(watches.status.get() == "picked.wch saved." && watches.recentFiles.get().rfind(pickedFile.string(), 0) == 0);
		watches.run("insertSeparator", {}, error);
		CHECK(watches.status.get() == "picked.wch *" && text(4, 6).empty() && text(5, 6) == "renamed");
	}
	/* the game's own properties, by name: read by the engine as text, named
	 * values by their names, changes counted, saved as Chimera saves them */
	watches.run("newList", {}, error);
	watches.set("previousType", int64_t{2}, error);
	CHECK(watches.run("addProperty", {std::string("Steps")}, error).has_value());
	CHECK(watches.run("addProperty", {std::string("Status")}, error).has_value());
	CHECK(!watches.run("addProperty", {std::string("Nope")}, error) && error == "the game has no property Nope");
	auto stepsNow = [&] {
		const std::vector<uint8_t> r = session.readDomain("RAM");
		return std::to_string(r[4] | (r[5] << 8) | (r[6] << 16) | (static_cast<uint32_t>(r[7]) << 24));
	};
	CHECK(d.until([&] { return text(0, 1) == stepsNow() && text(1, 1) == "Playing"; }, 10));
	CHECK(text(0, 0) == watch::hex(4, watch::addressDigits(ramSize - 1)) && text(0, 5) == "RAM" && text(0, 8) == "Game property");
	/* a few frames each way: every frame Steps reads differently is a change */
	int64_t expectChanges = number(0, 3);
	std::string last = stepsNow();
	for (const char *key : {"Up", "Up", "Left", "Left", "Right", "Right", "Down", "Down"})
	{
		session.key(key, true);
		step();
		session.key(key, false);
		const std::string nowSteps = stepsNow();
		if (nowSteps != last) expectChanges++;
		last = nowSteps;
		CHECK(d.until([&] { return text(0, 1) == nowSteps && number(0, 3) == expectChanges; }, 10));
	}
	CHECK(expectChanges > 0);
	CHECK(!watches.run("setDisplay", {int64_t{0}, int64_t{2}}, error));
	watches.run("setOnScreen", {int64_t{1}, true}, error);
	CHECK(watches.onScreenText.get() == "Status: Playing");
	CHECK(watches.run("save", {(dir / "props.wch").string()}, error).has_value());
	CHECK((nl + readFile(dir / "props.wch")).find(nl + watch::hex(4, watch::addressDigits(ramSize)) + "\tp\tu\t0\tRAM\tSteps" + nl) != std::string::npos);
	watches.run("newList", {}, error);
	CHECK(watches.run("open", {(dir / "props.wch").string()}, error).has_value() && watches.count.get() == 2);
	CHECK(d.until([&] { return text(0, 1) == stepsNow() && text(1, 1) == "Playing"; }, 10));
	/* 8 bytes (issue 474): a double, and the same bytes the other way round in hex; a float does not fit them;
	 * saved with Chimera's own letters for them (q, F) and read back */
	watches.run("newList", {}, error);
	CHECK(watches.run("add", {std::string("RAM"), int64_t{8}, int64_t{8}, int64_t{8}, false, std::string("a double")}, error).has_value());
	CHECK(watches.run("add", {std::string("RAM"), int64_t{8}, int64_t{8}, int64_t{2}, true, std::string("big-endian hex")}, error).has_value());
	CHECK(!watches.run("add", {std::string("RAM"), int64_t{8}, int64_t{8}, int64_t{7}, false, std::string("")}, error));
	auto qword = [&](bool big) {
		const std::vector<uint8_t> r = session.readDomain("RAM");
		uint64_t v = 0;
		for (int k = 0; k < 8; k++) v |= uint64_t{r[static_cast<size_t>(8 + k)]} << (8 * (big ? 7 - k : k));
		return v;
	};
	auto showsQword = [&] {
		return text(0, 1) == watch::format(qword(false), 8, watch::Display::Double) && text(1, 1) == watch::format(qword(true), 8, watch::Display::Hex);
	};
	step();
	CHECK(d.until(showsQword, 10));
	CHECK(text(0, 8) == "Double" && text(1, 1).size() == 16);
	CHECK(watches.run("save", {(dir / "eight.wch").string()}, error).has_value());
	const std::string eight = readFile(dir / "eight.wch");
	CHECK(eight.find("\tq\tF\t0\tRAM\ta double") != std::string::npos && eight.find("\tq\th\t1\tRAM\tbig-endian hex") != std::string::npos);
	watches.run("newList", {}, error);
	CHECK(watches.run("open", {(dir / "eight.wch").string()}, error).has_value() && watches.count.get() == 2);
	step();
	CHECK(d.until(showsQword, 10));
	/* Edit > Undo and Redo (issue 682): every change to the list can be
	 * taken back and done again - an add, an edit, a move, a removal, a
	 * separator's text, a new list, a file opened - and the list taken back
	 * to the one saved is not changed */
	{
		const int failedBefore = failures;
		watches.run("newList", {}, error);
		watches.run("forgetHistory", {}, error);
		CHECK(!watches.canUndo.get() && !watches.canRedo.get());
		auto notes = [&] {
			std::string all;
			for (int64_t r = 0; r < watches.count.get(); r++) all += (r == 0 ? "" : ",") + text(r, 6);
			return all;
		};
		auto undo = [&] { return watches.run("undo", {}, error).has_value(); };
		auto redo = [&] { return watches.run("redo", {}, error).has_value(); };
		watches.run("add", {std::string("RAM"), int64_t{0}, int64_t{1}, int64_t{0}, false, std::string("one")}, error);
		watches.run("add", {std::string("RAM"), int64_t{1}, int64_t{1}, int64_t{0}, false, std::string("two")}, error);
		watches.run("addSeparator", {std::string("group")}, error);
		CHECK(notes() == "one,two,group" && watches.canUndo.get());
		/* an add */
		CHECK(undo() && notes() == "one,two" && watches.canRedo.get());
		CHECK(redo() && notes() == "one,two,group" && !watches.canRedo.get());
		/* an edit of a watch: its note, size and display */
		watches.run("select", {int64_t{0}, std::string("only")}, error);
		CHECK(watches.run("editSelected", {int64_t{2}, int64_t{2}, int64_t{0}, std::string(""), std::string("renamed")}, error).has_value());
		CHECK(notes() == "renamed,two,group" && number(0, 7) == 2);
		CHECK(undo() && notes() == "one,two,group" && number(0, 7) == 1 && text(0, 8) == "Unsigned");
		CHECK(redo() && notes() == "renamed,two,group" && number(0, 7) == 2);
		/* a move */
		watches.run("select", {int64_t{0}, std::string("only")}, error);
		watches.run("moveSelected", {std::string("down")}, error);
		CHECK(notes() == "two,renamed,group");
		CHECK(undo() && notes() == "renamed,two,group");
		/* a separator's text, which Edit Separator starts from (issue 690) */
		watches.run("select", {int64_t{2}, std::string("only")}, error);
		std::string sep;
		fromValue(*watches.run("separatorText", {}, error), sep);
		CHECK(sep == "group");
		watches.run("editSeparators", {std::string("new group")}, error);
		fromValue(*watches.run("separatorText", {}, error), sep);
		CHECK(sep == "new group" && notes() == "renamed,two,new group");
		CHECK(undo() && notes() == "renamed,two,group");
		/* a removal */
		watches.run("select", {int64_t{1}, std::string("only")}, error);
		watches.run("removeSelected", {}, error);
		CHECK(notes() == "renamed,group");
		CHECK(undo() && notes() == "renamed,two,group");
		/* the change counts cleared are no change to the list: the removal taken back can still be done again */
		watches.run("clearChangeCounts", {}, error);
		CHECK(watches.canRedo.get());
		CHECK(redo() && notes() == "renamed,group");
		CHECK(undo() && notes() == "renamed,two,group");
		/* a new list */
		watches.run("newList", {}, error);
		CHECK(watches.count.get() == 0);
		CHECK(undo() && notes() == "renamed,two,group");
		/* saved, then another file opened: taken back, the list saved and its file, unchanged */
		const fs::path kept = dir / "kept.wch";
		CHECK(watches.run("save", {kept.string()}, error).has_value() && !watches.changed.get());
		CHECK(watches.run("open", {(dir / "eight.wch").string()}, error).has_value() && notes() == "a double,big-endian hex");
		CHECK(undo() && notes() == "renamed,two,group" && watches.path.get() == kept.string() && !watches.changed.get());
		CHECK(redo() && notes() == "a double,big-endian hex" && watches.path.get() == (dir / "eight.wch").string() && !watches.changed.get());
		CHECK(undo() && notes() == "renamed,two,group");
		/* an edit after an undo: nothing is left to redo; and undone back to the list saved, it is not changed */
		watches.run("addSeparator", {std::string("more")}, error);
		CHECK(!watches.canRedo.get() && watches.changed.get());
		CHECK(undo() && !watches.changed.get() && watches.status.get() == "kept.wch");
		/* the window closed: nothing to take back */
		watches.run("forgetHistory", {}, error);
		CHECK(!watches.canUndo.get() && !watches.canRedo.get() && !undo());
		/* not in the file */
		CHECK(readFile(kept).find("Undo") == std::string::npos);
		std::printf("ram watch: undo and redo, of an add, an edit, a move, a separator's text, a removal, a new list and a file "
					"opened: %d checks failed\n", failures - failedBefore);
	}
	session.key("Down", false);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* The hex editor: the lines on screen read after every frame, shown by
 * size and byte order, the values that changed marked; a poke written into
 * the machine; bytes found */
bool hexEditor(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	HexEditorViewModel hex(d, session);
	/* its window open: read again after each frame */
	hex.watching.set(true);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get() && !hex.domains.get().empty(); }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	hex.set("domain", std::string("RAM"), error);
	std::vector<uint8_t> ram = session.readDomain("RAM");
	const int64_t size = static_cast<int64_t>(ram.size());
	CHECK(size >= 256 && hex.lineCount.get() == (size + 15) / 16 && hex.writable.get());
	RowModel &lines = *hex.rowLists()[0].model;
	/* a view's count of the lines, as Qt's list keeps it: taken when it
	 * starts and at each reset, grown by appends. The lines read after the
	 * window's height was known were not announced as a new count, and the
	 * editor stayed empty (issue 471) */
	int64_t viewRows = lines.rowCount();
	Connection viewReset = lines.reset.connect([&] { viewRows = lines.rowCount(); });
	Connection viewAppend = lines.appended.connect([&](int64_t, int64_t) { viewRows = lines.rowCount(); });
	hex.set("visibleLines", int64_t{8}, error);
	auto text = [&](int64_t row, int32_t column) {
		std::string t;
		fromValue(lines.cell(row, column), t);
		return t;
	};
	auto flag = [&](int64_t row, int32_t column) {
		bool b = false;
		fromValue(lines.cell(row, column), b);
		return b;
	};
	const int digits = watch::addressDigits(size - 1);
	auto byteText = [](uint8_t b) { return watch::format(b, 1, watch::Display::Hex); };
	auto showsRam = [&](int64_t top) {
		if (lines.rowCount() != 8) return false;
		for (int64_t r = 0; r < 8; r++)
		{
			const int64_t address = (top + r) * 16;
			if (text(r, 0) != watch::hex(address, digits)) return false;
			for (int k = 0; k < 16; k++)
				if (text(r, 1 + 2 * k) != byteText(ram[static_cast<size_t>(address + k)])) return false;
		}
		return true;
	};
	CHECK(d.until([&] { ram = session.readDomain("RAM"); return showsRam(0); }, 10));
	CHECK(viewRows == 8);
	/* the text the bytes spell */
	{
		std::string spelled;
		for (int k = 0; k < 16; k++) spelled += ram[static_cast<size_t>(k)] >= 0x20 && ram[static_cast<size_t>(k)] < 0x7F ? static_cast<char>(ram[static_cast<size_t>(k)]) : '.';
		CHECK(text(0, 33) == spelled);
	}
	/* two bytes a value, each end first */
	hex.set("size", int64_t{2}, error);
	CHECK(d.until([&] { return text(0, 1) == watch::format(ram[0] | (ram[1] << 8), 2, watch::Display::Hex); }, 10));
	CHECK(text(0, 3) == watch::format(ram[2] | (ram[3] << 8), 2, watch::Display::Hex) && text(0, 17).empty());
	hex.set("bigEndian", true, error);
	CHECK(d.until([&] { return text(0, 1) == watch::format((ram[0] << 8) | ram[1], 2, watch::Display::Hex); }, 10));
	hex.set("bigEndian", false, error);
	hex.set("size", int64_t{1}, error);
	/* scrolled */
	hex.set("topLine", int64_t{3}, error);
	CHECK(d.until([&] { return showsRam(3); }, 10));
	/* a frame: the bytes it changed are marked, and no others */
	const std::vector<uint8_t> before = session.readDomain("RAM");
	session.key("Down", true);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 1; }, 20));
	const std::vector<uint8_t> atOne = session.readDomain("RAM");
	int64_t moved = -1;
	for (int64_t i = 0; i < size && moved < 0; i++)
		if (before[static_cast<size_t>(i)] != atOne[static_cast<size_t>(i)]) moved = i;
	CHECK(moved >= 0);
	if (moved < 0) return false;
	hex.run("goTo", {moved}, error);
	CHECK(hex.picked.get() == moved && moved / 16 >= hex.topLine.get() && moved / 16 < hex.topLine.get() + 8);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 2; }, 20));
	session.key("Down", false);
	const std::vector<uint8_t> atTwo = session.readDomain("RAM");
	ram = atTwo;
	CHECK(d.until([&] { return showsRam(hex.topLine.get()); }, 10));
	int64_t marked = 0;
	bool marksRight = true;
	for (int64_t r = 0; r < 8; r++)
		for (int k = 0; k < 16; k++)
		{
			const size_t a = static_cast<size_t>((hex.topLine.get() + r) * 16 + k);
			const bool differs = atOne[a] != atTwo[a];
			marksRight = marksRight && flag(r, 2 + 2 * k) == differs;
			marked += differs ? 1 : 0;
		}
	CHECK(marksRight && marked > 0);
	/* a poke: written into the machine, shown, and the states after this
	 * frame dropped */
	CHECK(hex.run("poke", {moved, std::string("AB")}, error).has_value());
	CHECK(d.until([&] { return session.readDomain("RAM")[static_cast<size_t>(moved)] == 0xAB; }, 10));
	ram = session.readDomain("RAM");
	CHECK(d.until([&] { return showsRam(hex.topLine.get()); }, 10));
	CHECK(session.greenEnd.get() <= session.frame.get());
	hex.set("size", int64_t{2}, error);
	hex.set("bigEndian", true, error);
	const int64_t at = (moved + 2) & ~int64_t{1};
	CHECK(hex.run("poke", {at, std::string("1234")}, error).has_value());
	CHECK(d.until([&] { ram = session.readDomain("RAM"); return ram[static_cast<size_t>(at)] == 0x12 && ram[static_cast<size_t>(at + 1)] == 0x34; }, 10));
	CHECK(!hex.run("poke", {at, std::string("12345")}, error) && !hex.run("poke", {at, std::string("zz")}, error));
	CHECK(!hex.run("poke", {size, std::string("00")}, error));
	hex.set("size", int64_t{1}, error);
	hex.set("bigEndian", false, error);
	/* found: the bytes poked, from the start */
	hex.set("picked", int64_t{-1}, error);
	CHECK(hex.run("find", {std::string("12 34")}, error).has_value());
	CHECK(d.until([&] { return hex.status.get().rfind("Found at", 0) == 0; }, 20));
	{
		/* the first place they are in the domain */
		int64_t expected = -1;
		for (int64_t i = 0; i + 1 < size && expected < 0; i++)
			if (ram[static_cast<size_t>(i)] == 0x12 && ram[static_cast<size_t>(i + 1)] == 0x34) expected = i;
		CHECK(hex.picked.get() == expected && hex.picked.get() / 16 >= hex.topLine.get() && hex.picked.get() / 16 < hex.topLine.get() + 8);
	}
	CHECK(!hex.run("find", {std::string("1")}, error) && !hex.run("find", {std::string("xy")}, error));
	/* as Chimera's: a click highlights an address, Shift every value to another, the title and the box say so */
	auto kind = [&](int64_t address) {
		int64_t k = -1;
		const int64_t row = address / 16 - hex.topLine.get();
		fromValue(lines.cell(row, 34 + static_cast<int32_t>(address % 16)), k);
		return k;
	};
	hex.run("goTo", {int64_t{0x20}}, error);
	hex.run("click", {int64_t{0x22}, std::string("only")}, error);
	hex.run("click", {int64_t{0x25}, std::string("range")}, error);
	CHECK(hex.picked.get() == 0x22 && hex.secondaryCount.get() == 3 && kind(0x22) == 1 && kind(0x24) == 2 && kind(0x26) == 0);
	CHECK(hex.title.get() == "Hex Editor - Editing Address 0x" + watch::hex(0x22, digits == 4 ? 4 : digits) + " (Selected 0x4)");
	CHECK(hex.boxTitle.get().find(" RAM  -  0x") != std::string::npos && hex.header.get().rfind("0  1  2", 0) == 0);
	/* Ctrl toggles one beside it; Escape lets them all go */
	hex.run("click", {int64_t{0x24}, std::string("toggle")}, error);
	CHECK(hex.secondaryCount.get() == 2 && kind(0x24) == 0);
	hex.run("key", {std::string("Escape")}, error);
	CHECK(hex.picked.get() == -1 && hex.secondaryCount.get() == 0 && hex.title.get() == "Hex Editor");
	/* typed: two digits write a byte and move on, as Chimera's */
	hex.run("click", {int64_t{0x30}, std::string("only")}, error);
	hex.run("type", {std::string("c")}, error);
	CHECK(hex.nibbles.get() == "C" && hex.boxTitle.get().find("Typing: (C)") != std::string::npos);
	hex.run("type", {std::string("5")}, error);
	CHECK(session.readDomain("RAM")[0x30] == 0xC5 && hex.picked.get() == 0x31 && hex.nibbles.get().empty());
	/* the keys move as Chimera's: Right a value, Down a line, Shift-Right takes the one left */
	hex.run("key", {std::string("Down")}, error);
	CHECK(hex.picked.get() == 0x41);
	hex.run("key", {std::string("Right"), true}, error);
	CHECK(hex.picked.get() == 0x42 && hex.secondaryCount.get() == 1 && kind(0x41) == 2);
	hex.run("key", {std::string("Home")}, error);
	CHECK(hex.picked.get() == 0 && hex.secondaryCount.get() == 0);
	/* increment and decrement */
	hex.run("click", {int64_t{0x30}, std::string("only")}, error);
	hex.run("increment", {}, error);
	CHECK(session.readDomain("RAM")[0x30] == 0xC6);
	hex.run("decrement", {}, error);
	hex.run("decrement", {}, error);
	CHECK(session.readDomain("RAM")[0x30] == 0xC4);
	/* copied as bytes run together, exported as values with a space, pasted from the address highlighted */
	hex.run("click", {int64_t{0x31}, std::string("range")}, error);
	CHECK(hex.run("copyText", {}, error) == Value(std::string("C4") + watch::format(session.readDomain("RAM")[0x31], 1, watch::Display::Hex)));
	CHECK(hex.run("exportText", {}, error) == Value(std::string("C4 ") + watch::format(session.readDomain("RAM")[0x31], 1, watch::Display::Hex)));
	hex.run("click", {int64_t{0x50}, std::string("only")}, error);
	hex.run("paste", {std::string("de ad-be:ef")}, error);
	ram = session.readDomain("RAM");
	CHECK(ram[0x50] == 0xDE && ram[0x51] == 0xAD && ram[0x52] == 0xBE && ram[0x53] == 0xEF);
	/* found again: "DE AD" from the start; before it there is none, so none is found, as Chimera's */
	hex.run("key", {std::string("Home")}, error);
	CHECK(hex.run("findNext", {std::string("DEAD")}, error) == Value(int64_t{0x50}) && hex.findString.get() == "DEAD" && hex.secondaryCount.get() == 1);
	CHECK(hex.run("findPrev", {}, error) == Value(int64_t{-1}) && hex.status.get() == "Not found");
	CHECK(hex.run("textBytes", {std::string("AZ")}, error) == Value(std::string("415A")));
	/* a .tbl file: its characters shown, and looked for */
	const std::filesystem::path dir = std::filesystem::temp_directory_path() /
		("chimera-test-hex-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directories(dir);
	std::ofstream(dir / "game.tbl", std::ios::binary) << "DE=X\nAD=Y\n";
	CHECK(hex.run("loadTable", {(dir / "game.tbl").string()}, error) == Value(int64_t{2}) && hex.recentTables.get() == (dir / "game.tbl").string());
	CHECK(hex.run("textBytes", {std::string("XY")}, error) == Value(std::string("DEAD")));
	hex.run("goTo", {int64_t{0x50}}, error);
	CHECK(d.until([&] { return text(0x50 / 16 - hex.topLine.get(), 50) == "X" && text(0x50 / 16 - hex.topLine.get(), 52) == "?"; }, 10));
	hex.run("closeTable", {}, error);
	CHECK(hex.tableFile.get().empty() && d.until([&] { return text(0x50 / 16 - hex.topLine.get(), 50) == "."; }, 10));
	/* saved as binary and as text; a file imported over the domain's start */
	CHECK(hex.run("saveBinary", {(dir / "ram.bin").string()}, error).has_value());
	CHECK(std::filesystem::file_size(dir / "ram.bin") == static_cast<uintmax_t>(size));
	CHECK(hex.run("saveText", {(dir / "ram.txt").string()}, error).has_value());
	{
		std::ifstream in(dir / "ram.txt", std::ios::binary);
		std::string first;
		std::getline(in, first);
		CHECK(first.rfind(watch::format(ram[0], 1, watch::Display::Hex) + " ", 0) == 0 && first.size() >= 48);
	}
	std::ofstream(dir / "in.bin", std::ios::binary) << std::string("\x11\x22\x33", 3);
	CHECK(hex.run("importBinary", {(dir / "in.bin").string()}, error) == Value(int64_t{3}));
	ram = session.readDomain("RAM");
	CHECK(ram[0] == 0x11 && ram[1] == 0x22 && ram[2] == 0x33);
	/* Custom Colors kept as JSON; Reset to Default */
	hex.run("setColor", {std::string("Highlight"), std::string("#112233")}, error);
	CHECK(hex.colors.get() == "{\"Highlight\": \"#112233\"}");
	CHECK(!hex.run("setColor", {std::string("Nope"), std::string("#000000")}, error));
	hex.run("resetColors", {}, error);
	CHECK(hex.colors.get() == "{}");
	/* a bus is offered and written as any domain (issue 456); one that cannot be written says so */
	CHECK(hex.domains.get() == "RAM,VRAM,Bus,Bus (peeks)");
	hex.set("size", int64_t{1}, error);
	hex.set("domain", std::string("Bus"), error);
	CHECK(d.until([&] { return hex.lineCount.get() == 0x30000 / 16 && hex.writable.get(); }, 20));
	CHECK(hex.run("poke", {int64_t{0x2a00}, std::string("C3")}, error).has_value());
	CHECK(session.run("readMemory", {std::string("Bus"), int64_t{0x2a00}, int64_t{1}}, error) == Value(std::string("\xc3")));
	hex.set("domain", std::string("Bus (peeks)"), error);
	CHECK(d.until([&] { return hex.lineCount.get() == 0x30000 / 16 && !hex.writable.get(); }, 20));
	CHECK(!hex.run("poke", {int64_t{0x2a00}, std::string("C3")}, error).has_value());
	hex.set("domain", std::string("RAM"), error);
	std::error_code ec;
	std::filesystem::remove_all(dir, ec);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

/* The piano roll's editing: frames put in, taken out, cloned, cleared,
 * copied and pasted, cut off - each one step to undo - and markers that
 * move with the frames when bound to them */
bool pianoRollEditing(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	/* edits before the current frame run the machine back to where it was */
	session.autoRestore.set(true);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	for (int i = 0; i < 10; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 10; }, 20));
	/* frame f holds button f % 8 */
	for (int64_t f = 0; f < 10; f++) roll.run("paint", {f, f, f % 8, true}, error);
	auto masks = [&] {
		std::vector<Buttons> read(static_cast<size_t>(inputs.size()));
		inputs.read(0, read);
		std::vector<uint64_t> m;
		for (const Buttons &b : read) m.push_back(b.low());
		return m;
	};
	auto bit = [](int64_t b) { return uint64_t{1} << b; };
	const std::vector<uint64_t> start = masks();
	CHECK(start.size() == 10 && start[3] == bit(3) && start[9] == bit(1));
	/* the frames in view whose state the greenzone holds; those an edit
	 * took out of it, still known as run; a frame put in, never run */
	{
		using P = PianoRollViewModel;
		auto flags = [&](int64_t f) { return roll.frames().rowFlags(f); };
		roll.visibleFrames.set(12);
		roll.topFrame.set(0);
		CHECK(d.until([&] { return session.hasState(9); }, 20));
		/* the roll told of it once the machine reports: the edits' one way back (issue 689) may be done before */
		CHECK(d.until([&] { return (flags(5) & P::kGreen) && (flags(5) & P::kStated) && (flags(5) & P::kRan); }, 20));
		/* the machine done with the edits before (each ran it back to frame
		 * 10): an edit it has not got to yet would be run past by them, and
		 * the states after it made again */
		session.onMachineWait([](ce_session *) {});
		session.autoRestore.set(false);
		roll.run("toggle", {int64_t{3}, int64_t{6}}, error);
		CHECK(d.until([&] { return session.frame.get() == 3 && !session.hasState(5); }, 20));
		CHECK(!(flags(5) & P::kGreen) && !(flags(5) & P::kStated) && (flags(5) & P::kRan));
		roll.run("insertFrames", {int64_t{4}, int64_t{1}}, error);
		CHECK(!(flags(4) & P::kRan) && (flags(6) & P::kRan));
		roll.run("undo", {}, error);
		roll.run("undo", {}, error);
		CHECK(masks() == start);
		session.autoRestore.set(true);
		session.run("seek", {int64_t{10}}, error);
		CHECK(d.until([&] { return session.frame.get() == 10; }, 20));
		roll.visibleFrames.set(0);
	}
	/* lag frames hidden, as Chimera's TAStudio hides them: of a run, the
	 * first N; the rest of a longer run shown; with "hide was lag frames",
	 * the ones an edit took out of the greenzone too */
	{
		std::vector<bool> lags;
		for (int64_t f = 0; f < 10; f++) lags.push_back(inputs.lagAt(f));
		for (int64_t f = 0; f < 10; f++) inputs.setLag(f, f == 2 || f == 3 || f == 4 || f == 7);
		RowModel &rows = roll.frames();
		CHECK(rows.nextShown(1) == 2 && rows.nextShown(-1) == 0);
		roll.lagFramesToHide.set(2);
		CHECK(roll.frameHidden(2) && roll.frameHidden(3) && !roll.frameHidden(4) && roll.frameHidden(7) && !roll.frameHidden(8));
		CHECK(rows.nextShown(1) == 4 && rows.nextShown(4) == 5 && rows.nextShown(6) == 8 && rows.nextShown(-1) == 0);
		CHECK(roll.shownFrom(8, -2) == 5 && roll.shownFrom(0, 3) == 5);
		roll.lagFramesToHide.set(3);
		CHECK(rows.nextShown(1) == 5);
		/* out of the greenzone, a frame that was lag is shown unless asked */
		session.autoRestore.set(false);
		roll.run("toggle", {int64_t{6}, int64_t{6}}, error);
		CHECK(d.until([&] { return session.frame.get() == 6 && session.greenEnd.get() == 6; }, 20));
		inputs.setLag(7, true);
		CHECK(!roll.frameHidden(7));
		roll.hideWasLagFrames.set(true);
		CHECK(roll.frameHidden(7));
		roll.hideWasLagFrames.set(false);
		roll.lagFramesToHide.set(0);
		CHECK(!roll.frameHidden(2) && rows.nextShown(1) == 2);
		roll.run("undo", {}, error);
		CHECK(masks() == start);
		session.autoRestore.set(true);
		for (int64_t f = 0; f < 10; f++) inputs.setLag(f, lags[static_cast<size_t>(f)]);
		session.run("seek", {int64_t{10}}, error);
		CHECK(d.until([&] { return session.frame.get() == 10; }, 20));
	}
	auto undoTo = [&](const std::vector<uint64_t> &want) {
		roll.run("undo", {}, error);
		return masks() == want;
	};
	/* put in */
	CHECK(roll.run("insertFrames", {int64_t{3}, int64_t{2}}, error).has_value());
	std::vector<uint64_t> want = start;
	want.insert(want.begin() + 3, 2, 0);
	CHECK(masks() == want && roll.frameCount.get() == 12);
	CHECK(undoTo(start) && roll.frameCount.get() == 10);
	roll.run("redo", {}, error);
	CHECK(masks() == want);
	CHECK(undoTo(start));
	/* taken out */
	CHECK(roll.run("deleteFrames", {int64_t{2}, int64_t{4}}, error).has_value());
	want = start;
	want.erase(want.begin() + 2, want.begin() + 5);
	CHECK(masks() == want);
	CHECK(undoTo(start));
	/* cloned after themselves */
	CHECK(roll.run("cloneFrames", {int64_t{1}, int64_t{2}}, error).has_value());
	want = start;
	want.insert(want.begin() + 3, {start[1], start[2]});
	CHECK(masks() == want);
	CHECK(undoTo(start));
	/* cleared */
	CHECK(roll.run("clearFrames", {int64_t{5}, int64_t{6}}, error).has_value());
	want = start;
	want[5] = want[6] = 0;
	CHECK(masks() == want);
	CHECK(undoTo(start));
	/* copied, pasted over, pasted in */
	CHECK(roll.run("copyFrames", {int64_t{0}, int64_t{2}}, error).has_value() && roll.clipboardFrames.get() == 3);
	CHECK(roll.run("pasteFrames", {int64_t{8}}, error).has_value());
	want = start;
	want[8] = start[0];
	want[9] = start[1];
	want.push_back(start[2]);
	CHECK(masks() == want);
	CHECK(undoTo(start));
	CHECK(roll.run("pasteInsertFrames", {int64_t{5}}, error).has_value());
	want = start;
	want.insert(want.begin() + 5, {start[0], start[1], start[2]});
	CHECK(masks() == want);
	CHECK(undoTo(start));
	/* cut: kept to paste, and taken out */
	CHECK(roll.run("cutFrames", {int64_t{1}, int64_t{2}}, error).has_value() && roll.clipboardFrames.get() == 2);
	want = start;
	want.erase(want.begin() + 1, want.begin() + 3);
	CHECK(masks() == want);
	CHECK(undoTo(start));
	/* cut off */
	CHECK(roll.run("truncate", {int64_t{6}}, error).has_value() && roll.frameCount.get() == 6);
	CHECK(undoTo(start) && roll.frameCount.get() == 10);
	/* refused */
	CHECK(!roll.run("deleteFrames", {int64_t{8}, int64_t{12}}, error) && error == "the frames go from 0 to 9");
	CHECK(!roll.run("insertFrames", {int64_t{11}, int64_t{1}}, error));
	/* markers stay on their frames, unless bound to the frames */
	roll.run("addMarker", {int64_t{5}, std::string("five")}, error);
	roll.run("addMarker", {int64_t{8}, std::string("eight")}, error);
	auto markerAt = [&](int64_t f) { return roll.rowLists()[0].model->rowNote(f); };
	roll.run("insertFrames", {int64_t{3}, int64_t{2}}, error);
	CHECK(markerAt(5) == "five" && markerAt(8) == "eight");
	roll.run("undo", {}, error);
	roll.set("bindMarkers", true, error);
	roll.run("insertFrames", {int64_t{3}, int64_t{2}}, error);
	CHECK(markerAt(7) == "five" && markerAt(10) == "eight" && markerAt(5).empty() && roll.markerCount.get() == 2);
	roll.run("deleteFrames", {int64_t{6}, int64_t{7}}, error);
	CHECK(markerAt(8) == "eight" && roll.markerCount.get() == 1);
	roll.run("undo", {}, error);
	CHECK(markerAt(7) == "five" && markerAt(10) == "eight");
	roll.run("undo", {}, error);
	CHECK(markerAt(5) == "five" && markerAt(8) == "eight" && masks() == start);
	/* the machine follows: the edits before it were honoured */
	CHECK(d.until([&] { return session.frame.get() == 10; }, 30));
	/* going back after an edit adds no frames, however soon the machine gets
	 * there: it follows a shorter movie to its end, and goes on to where the
	 * first edit found it once an undo gives the frames back */
	CHECK(roll.run("deleteFrames", {int64_t{2}, int64_t{4}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 7; }, 30) && masks().size() == 7);
	CHECK(undoTo(start));
	CHECK(d.until([&] { return session.frame.get() == 10; }, 30) && masks() == start);
	CHECK(roll.run("truncate", {int64_t{6}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 6; }, 30) && masks().size() == 6);
	CHECK(undoTo(start));
	CHECK(d.until([&] { return session.frame.get() == 10; }, 30) && masks() == start);
	/* and no seek cut short by an edit said it could not go somewhere */
	CHECK(session.status.get().find("Could not go") == std::string::npos);
	/* the undo history, step by step, by Chimera's names */
	{
		RowModel *history = nullptr;
		for (const auto &r : roll.rowLists())
			if (r.name == "history") history = r.model;
		CHECK(history != nullptr);
		if (history == nullptr) return false;
		auto stepName = [&](int64_t i) {
			std::string n;
			fromValue(history->cell(i, 0), n);
			return n;
		};
		auto done = [&](int64_t i) {
			bool b = false;
			fromValue(history->cell(i, 1), b);
			return b;
		};
		CHECK(roll.run("clearHistory", {}, error).has_value() && history->rowCount() == 0);
		roll.run("paint", {int64_t{2}, int64_t{2}, int64_t{4}, true}, error);
		roll.run("insertFrames", {int64_t{3}, int64_t{2}}, error);
		roll.run("deleteFrames", {int64_t{3}, int64_t{4}}, error);
		roll.run("toggle", {int64_t{2}, int64_t{4}}, error);
		CHECK(history->rowCount() == 4);
		CHECK(stepName(0) == "Set P1 A(On): 2" && stepName(1) == "Insert 2 frames: 3" && stepName(2) == "Delete 2 frames from 3-4" &&
			stepName(3) == "Toggle P1 A: 2");
		CHECK(roll.run("undoTo", {int64_t{1}}, error).has_value() && done(1) && !done(2) && !done(3) && history->rowCount() == 4);
		CHECK(stepName(2) == "Delete 2 frames from 3-4" && stepName(3) == "Toggle P1 A: 2");
		CHECK(roll.run("redoTo", {int64_t{2}}, error).has_value() && done(2) && !done(3));
		CHECK(roll.run("undoTo", {int64_t{-1}}, error).has_value() && !done(0) && masks() == start);
		CHECK(roll.run("redoTo", {int64_t{3}}, error).has_value() && done(3));
		CHECK(roll.run("clearHistoryTo", {int64_t{1}}, error).has_value() && history->rowCount() == 2 && stepName(0) == "Delete 2 frames from 3-4");
		roll.maxUndoSteps.set(1);
		CHECK(history->rowCount() == 1 && stepName(0) == "Toggle P1 A: 2");
		roll.run("undo", {}, error);
		roll.maxUndoSteps.set(1000);
		/* what is left done stays, the base the tests below start from */
		roll.run("paint", {int64_t{2}, int64_t{2}, int64_t{4}, false}, error);
		CHECK(masks() == start);
	}
	/* editing the shown columns alone (TAStudio's "allow editing hidden
	 * columns" off): the hidden column's presses stay on their frames */
	{
		const uint64_t h = bit(2);
		CHECK(roll.run("hideColumn", {session.buttonNames()[2]}, error).has_value());
		roll.editHiddenColumns.set(false);
		CHECK(roll.run("insertFrames", {int64_t{1}, int64_t{2}}, error).has_value());
		std::vector<uint64_t> want(12, 0);
		for (size_t f = 0; f < 10; f++) want[f] |= start[f] & h;
		want[0] |= start[0] & ~h;
		for (size_t f = 1; f < 10; f++) want[f + 2] |= start[f] & ~h;
		CHECK(masks() == want && roll.frameCount.get() == 12);
		CHECK(undoTo(start) && roll.frameCount.get() == 10);
		CHECK(roll.run("deleteFrames", {int64_t{3}, int64_t{4}}, error).has_value());
		want.assign(10, 0);
		for (size_t f = 0; f < 10; f++) want[f] = (start[f] & h) | (f < 3 ? start[f] & ~h : f + 2 < 10 ? start[f + 2] & ~h : 0);
		CHECK(masks() == want && roll.frameCount.get() == 10);
		CHECK(undoTo(start));
		CHECK(roll.run("clearFrames", {int64_t{1}, int64_t{3}}, error).has_value());
		want = start;
		for (size_t f = 1; f <= 3; f++) want[f] &= h;
		CHECK(masks() == want);
		CHECK(undoTo(start));
		/* cut off: the shown columns cleared, the empty frames at the end
		 * taken off; a hidden press keeps its frame */
		CHECK(roll.run("truncate", {int64_t{5}}, error).has_value());
		CHECK(masks() == std::vector<uint64_t>(start.begin(), start.begin() + 5));
		CHECK(undoTo(start) && roll.frameCount.get() == 10);
		CHECK(roll.run("truncate", {int64_t{1}}, error).has_value());
		CHECK(masks() == (std::vector<uint64_t>{start[0], 0, h}));
		CHECK(undoTo(start));
		/* recorded: a hidden button's key held still goes into the movie (user-decided, 2026-12-09,
		 * issue 762; it did not before) */
		{
			session.recordingMode.set(true);
			size_t down = 0;
			while (down < session.buttonNames().size() && session.buttonNames()[down].find("Down") == std::string::npos) down++;
			CHECK(down < session.buttonNames().size() && down != 2);
			roll.run("hideColumn", {session.buttonNames()[down]}, error);
			session.run("seek", {int64_t{10}}, error);
			CHECK(d.until([&] { return session.frame.get() == 10; }, 20));
			session.key("Down", true);
			session.run("frameAdvance", {}, error);
			CHECK(d.until([&] { return session.frame.get() == 11; }, 20));
			session.key("Down", false);
			CHECK(inputs.size() == 11 && masks()[10] == bit(static_cast<int64_t>(down)));
			roll.run("showColumn", {session.buttonNames()[down]}, error);
			session.key("Down", true);
			session.run("frameAdvance", {}, error);
			CHECK(d.until([&] { return session.frame.get() == 12; }, 20));
			session.key("Down", false);
			CHECK(inputs.size() == 12 && masks()[11] == bit(static_cast<int64_t>(down)));
			roll.run("truncate", {int64_t{10}}, error);
			CHECK(masks() == start);
		}
		/* hidden columns edited again when it is back on */
		roll.editHiddenColumns.set(true);
		CHECK(roll.run("clearFrames", {int64_t{2}, int64_t{2}}, error).has_value() && masks()[2] == 0);
		CHECK(undoTo(start));
		roll.run("showAllColumns", {}, error);
	}
	/* a column painted with its pattern: with Alt held, or as patternMode
	 * says; each control's own pattern */
	{
		RowModel *patterns = nullptr;
		for (const auto &r : roll.rowLists())
			if (r.name == "patterns") patterns = r.model;
		CHECK(patterns != nullptr && patterns->rowCount() == static_cast<int64_t>(session.buttonNames().size() + session.axes().size()));
		if (patterns == nullptr) return false;
		auto text = [&](int64_t row, int32_t col) {
			std::string t;
			fromValue(patterns->cell(row, col), t);
			return t;
		};
		const std::string five = session.buttonNames()[5];
		CHECK(text(5, 0) == five && text(5, 1) == "On x1, Off x1");
		/* the settings window's pattern editor: a button's values are off and on,
		 * an analog control's its range, an inserted run at its rest */
		{
			auto number = [&](int64_t row, int32_t col) {
				int64_t n = -12345;
				fromValue(patterns->cell(row, col), n);
				return n;
			};
			CHECK(number(5, 5) == 0 && number(5, 6) == 1 && number(5, 7) == 0);
			if (!session.axes().empty())
			{
				const int64_t a = static_cast<int64_t>(session.buttonNames().size());
				const SessionViewModel::Axis &ax = session.axes()[0];
				CHECK(number(a, 5) == ax.min && number(a, 6) == ax.max && number(a, 7) == ax.neutral);
			}
		}
		auto columnFive = [&](int64_t from, int64_t to) {
			std::string bits;
			for (int64_t f = from; f <= to; f++) bits += (masks()[static_cast<size_t>(f)] >> 5 & 1) ? '1' : '0';
			return bits;
		};
		auto history = [&] {
			for (const auto &r : roll.rowLists())
				if (r.name == "history")
				{
					std::string n;
					fromValue(r.model->cell(r.model->rowCount() - 1, 0), n);
					return n;
				}
			return std::string();
		};
		/* Chimera's default: on a frame, off the next */
		CHECK(roll.run("press", {int64_t{0}, int64_t{5}, true}, error).has_value());
		roll.run("drag", {int64_t{3}, int64_t{5}}, error);
		CHECK(columnFive(0, 3) == "1010" && history() == "Paint Bool " + five + " from frame 0");
		CHECK(undoTo(start));
		/* its own: on two, off one, back to the second */
		CHECK(roll.run("setPattern", {five, std::string("On x2, Off x1"), int64_t{1}, true}, error).has_value());
		CHECK(text(5, 1) == "On x2, Off x1");
		roll.run("press", {int64_t{0}, int64_t{5}, true}, error);
		roll.run("drag", {int64_t{6}, int64_t{5}}, error);
		CHECK(columnFive(0, 6) == "1101010");
		CHECK(undoTo(start));
		/* begun on a held cell, it lets go */
		roll.run("press", {int64_t{5}, int64_t{5}, true}, error);
		roll.run("drag", {int64_t{7}, int64_t{5}}, error);
		CHECK(columnFive(4, 8) == "00000");
		CHECK(undoTo(start));
		/* always: without Alt too */
		roll.patternMode.set("always");
		roll.run("press", {int64_t{0}, int64_t{5}}, error);
		roll.run("drag", {int64_t{2}, int64_t{5}}, error);
		CHECK(columnFive(0, 2) == "110");
		CHECK(undoTo(start));
		/* autofire: on the Auto-hold columns only */
		roll.patternMode.set("autofire");
		roll.run("press", {int64_t{0}, int64_t{5}}, error);
		roll.run("drag", {int64_t{1}, int64_t{5}}, error);
		roll.run("drag", {int64_t{2}, int64_t{5}}, error);
		CHECK(columnFive(0, 2) == "111");
		CHECK(undoTo(start));
		CHECK(roll.run("toggleAutoHold", {five}, error) == Value(true));
		roll.run("press", {int64_t{0}, int64_t{5}}, error);
		roll.run("drag", {int64_t{2}, int64_t{5}}, error);
		CHECK(columnFive(0, 2) == "110");
		CHECK(undoTo(start));
		CHECK(roll.run("toggleAutoHold", {five}, error) == Value(false));
		roll.patternMode.set("never");
		/* what is not a pattern */
		CHECK(!roll.run("setPattern", {five, std::string("Maybe x2")}, error) && error == "\"Maybe\" is not On or Off");
		CHECK(!roll.run("setPattern", {five, std::string("On"), int64_t{3}}, error));
		CHECK(!roll.run("setPattern", {std::string("Nothing"), std::string("On")}, error));
		CHECK(roll.run("setPattern", {five, std::string("On x1, Off x1"), int64_t{0}, true}, error).has_value());
	}
	/* macros: frames saved as Chimera's TAStudio saves them, and placed */
	{
		namespace fs = std::filesystem;
		const fs::path dir = fs::temp_directory_path() / ("chimera-test-macro-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
		fs::create_directories(dir);
		const std::string file = (dir / "three.chimeraMacro").string();
		CHECK(roll.run("saveMacro", {int64_t{2}, int64_t{4}, file}, error).has_value());
		std::vector<std::string> lines;
		{
			std::ifstream in(file);
			for (std::string line; std::getline(in, line);) lines.push_back(line);
		}
		const std::vector<std::string> movieLines = inputs.lines(2, 4);
		CHECK(lines.size() == 7 && lines[0].rfind(session.buttonNames()[0] + "|", 0) == 0 && lines[0].find('#') == std::string::npos &&
			lines[0].back() != '|' && lines[1] == session.controllerName() && lines[3] == "False,True");
		CHECK(lines.size() == 7 && lines[4] == movieLines[0] && lines[6] == movieLines[2]);
		CHECK(roll.run("placeMacro", {int64_t{6}, file}, error).has_value());
		want = start;
		for (size_t i = 0; i < 3; i++) want[6 + i] = start[2 + i];
		CHECK(masks() == want && roll.recentMacros.get() == file);
		CHECK(undoTo(start));
		/* one column, pressed over what is there, put in before the frames */
		const std::string one = (dir / "one.chimeraMacro").string();
		{
			std::ofstream out(one, std::ios::binary);
			out << session.buttonNames()[4] << "\r\nSome Pad\r\n2\r\nTrue,False\r\n|A|\r\n|.|\r\n";
		}
		CHECK(roll.run("placeMacro", {int64_t{3}, one}, error).has_value());
		want = start;
		want.insert(want.begin() + 3, {bit(4), 0});
		CHECK(masks() == want);
		CHECK(undoTo(start));
		CHECK(roll.recentMacros.get() == one + "\n" + file);
		/* a column the movie does not have */
		const std::string other = (dir / "other.chimeraMacro").string();
		{
			std::ofstream out(other, std::ios::binary);
			out << "P9 Laser\nLaser Gun\n10\nFalse,True\n|L|\n";
		}
		CHECK(!roll.run("placeMacro", {int64_t{0}, other}, error) &&
			error == "The selected macro is not compatible with the current core.\nMacro controller: Laser Gun\nMacro controller groups (\"players\" + 1) count: 10");
		CHECK(masks() == start);
		removeTree(dir);
	}
	/* cloned a number of times, as one edit */
	CHECK(roll.run("cloneFrames", {int64_t{1}, int64_t{2}, int64_t{3}}, error).has_value() && roll.frameCount.get() == 16);
	want = start;
	for (int i = 0; i < 3; i++) want.insert(want.begin() + 3, {start[1], start[2]});
	CHECK(masks() == want);
	CHECK(undoTo(start));
	CHECK(!roll.run("cloneFrames", {int64_t{1}, int64_t{2}, int64_t{0}}, error) && error == "a number of times from 1 to 100000");
	/* the frames copied picked again, where they were */
	CHECK(roll.run("copyFrames", {int64_t{4}, int64_t{6}}, error).has_value());
	roll.run("select", {int64_t{-1}, int64_t{-1}}, error);
	CHECK(roll.run("reselectClipboard", {}, error).has_value() && roll.selectFirst.get() == 4 && roll.selectLast.get() == 6);
	/* with the machine left at an edit, back to where the edits began
	 * (Chimera's green arrow) */
	CHECK(d.until([&] { return session.frame.get() == 10; }, 30));
	session.autoRestore.set(false);
	CHECK(roll.run("clearFrames", {int64_t{2}, int64_t{2}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 2; }, 30));
	CHECK(session.run("seekToRestore", {}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 10; }, 30));
	CHECK(undoTo(start));
	session.autoRestore.set(true);
	/* the review's fixes (2026-10-26): a row past the movie, empty, as
	 * Chimera's TAStudio has */
	CHECK(roll.frames().rowCount() == inputs.size() + 1 && roll.frames().cell(inputs.size(), 0) == Value(false));
	/* a marker set is a step of the history: undone it goes, redone it is back */
	error.clear();
	roll.run("addMarker", {int64_t{5}, std::string("here")}, error);
	CHECK(error.empty());
	CHECK(roll.run("markerAt", {int64_t{5}}, error) == Value(std::string("here")));
	roll.run("undo", {}, error);
	CHECK(roll.run("markerAt", {int64_t{5}}, error) != Value(std::string("here")));
	roll.run("redo", {}, error);
	CHECK(roll.run("markerAt", {int64_t{5}}, error) == Value(std::string("here")));
	/* a run repeated more times than a number holds is refused, not the program's end */
	roll.run("setPattern", {session.buttonNames()[0], std::string("On x99999999999999999999"), int64_t{0}, false}, error);
	CHECK(error.find("too many") != std::string::npos);
	/* another project opened: the last one's steps and selection are not its */
	roll.run("select", {int64_t{1}, int64_t{2}}, error);
	CHECK(roll.canUndo.get() && roll.selectFirst.get() == 1);
	const int64_t opensBefore = session.opens.get();
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.opens.get() > opensBefore && session.isOpen.get(); }, 60));
	CHECK(!roll.canUndo.get() && !roll.canRedo.get() && roll.selectFirst.get() == -1);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

/* Analog controls in the piano roll: a column each, its value shown; a
 * press picks a cell to edit, a drag paints its value, each one step */
bool pianoRollAxes(const char *slotsPackage, const char *rom)
{
	std::error_code ec;
	if (std::filesystem::file_size(slotsPackage, ec) == 0 || ec)
	{
		std::printf("SKIP analog controls: no slots package was made\n");
		return false;
	}
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	ControlsViewModel controls(d, session);
	std::string error;
	openGame(session, slotsPackage, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	for (int i = 0; i < 7; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 7; }, 20));
	RowModel &rows = roll.frames();
	CHECK(session.axes().size() == 1 && session.axes()[0].min == -100 && session.axes()[0].max == 100);
	CHECK(rows.columnCount() == 9 && rows.columnName(8) == "P1 Dial" && rows.columnShortName(8) == "Dl" && rows.columnIsNumber(8) && !rows.columnIsNumber(7));
	auto dial = [&](int64_t f) {
		int64_t v = -999;
		fromValue(rows.cell(f, 8), v);
		return v;
	};
	CHECK(dial(2) == 0);
	/* picked */
	CHECK(roll.run("press", {int64_t{2}, int64_t{8}}, error).has_value());
	CHECK(roll.pickedFrame.get() == 2 && roll.pickedAxis.get() == 0 && roll.axisName.get() == "P1 Dial" && roll.axisMin.get() == -100 && roll.axisMax.get() == 100 && roll.axisValue.get() == 0);
	/* set, and refused out of range */
	CHECK(roll.run("setAxis", {int64_t{2}, int64_t{0}, int64_t{50}}, error).has_value() && dial(2) == 50 && roll.axisValue.get() == 50);
	CHECK(!roll.run("setAxis", {int64_t{2}, int64_t{0}, int64_t{101}}, error) && error == "P1 Dial goes from -100 to 100");
	/* Chimera's analog keys on the picked cell: by one, by ten, to the ends, kept in range */
	auto nudge = [&](const char *how) {
		roll.run("nudgeAxis", {std::string(how)}, error);
		return dial(2);
	};
	CHECK(nudge("up") == 51 && nudge("down10") == 41 && nudge("up10") == 51 && nudge("down") == 50);
	CHECK(nudge("max") == 100 && nudge("up") == 100 && nudge("min") == -100 && nudge("down10") == -100);
	CHECK(roll.run("setAxis", {int64_t{2}, int64_t{0}, int64_t{50}}, error).has_value() && dial(2) == 50);
	/* a drag paints the pressed cell's value, one step */
	roll.run("setAxis", {int64_t{3}, int64_t{0}, int64_t{77}}, error);
	roll.run("press", {int64_t{3}, int64_t{8}}, error);
	roll.run("drag", {int64_t{4}, int64_t{8}}, error);
	roll.run("drag", {int64_t{5}, int64_t{8}}, error);
	CHECK(dial(3) == 77 && dial(4) == 77 && dial(5) == 77 && dial(6) == 0);
	roll.run("undo", {}, error);
	CHECK(dial(3) == 77 && dial(4) == 0 && dial(5) == 0);
	roll.run("undo", {}, error);
	CHECK(dial(3) == 0 && dial(2) == 50);
	/* a button pressed on the same frame keeps the dial */
	roll.run("press", {int64_t{2}, int64_t{4}}, error);
	CHECK(dial(2) == 50 && (inputs.at(2).low() >> 4 & 1) != 0);
	/* frames taken out and put back keep their dials */
	roll.run("deleteFrames", {int64_t{1}, int64_t{1}}, error);
	CHECK(dial(1) == 50);
	roll.run("undo", {}, error);
	CHECK(dial(2) == 50 && dial(1) == 0);
	/* the movie carries the dial */
	CHECK(inputs.text().find("50") != std::string::npos);
	/* an analog column's Auto-hold holds the value given (chimera issue
	 * 298), or its most when none was given */
	{
		auto recorded = [&](int n) {
			const int64_t end = inputs.size();
			session.run("seek", {end}, error);
			d.until([&] { return session.frame.get() == end; }, 20);
			for (int i = 0; i < n; i++) session.run("frameAdvance", {}, error);
			d.until([&] { return session.frame.get() == end + n; }, 20);
			std::string values;
			for (int64_t f = end; f < end + n; f++) values += std::to_string(dial(f)) + " ";
			return values;
		};
		/* what Chimera asks first: the value to hold, offering the frame's */
		std::string question;
		CHECK(fromValue(roll.run("autoHoldQuestion", {std::string("P1 Dial")}, error).value_or(Value()), question) &&
			question == "Hold P1 Dial at (from -100 to 100):" && roll.autoHoldMin.get() == -100 && roll.autoHoldMax.get() == 100);
		CHECK(fromValue(roll.run("autoHoldQuestion", {std::string("P1 A")}, error).value_or(Value()), question) && question.empty());
		CHECK(!roll.run("toggleAutoHold", {std::string("P1 Dial"), int64_t{120}}, error) && error == "P1 Dial goes from -100 to 100");
		CHECK(roll.run("toggleAutoHold", {std::string("P1 Dial"), int64_t{-40}}, error) == Value(true));
		CHECK(recorded(2) == "-40 -40 ");
		roll.patternKind.set("autofire");
		CHECK(recorded(4) == "-40 0 -40 0 ");
		roll.patternKind.set("hold");
		CHECK(roll.run("toggleAutoHold", {std::string("P1 Dial")}, error) == Value(false));
		CHECK(recorded(1) == "0 ");
		CHECK(roll.run("toggleAutoHold", {std::string("P1 Dial")}, error) == Value(true));
		CHECK(recorded(1) == "-40 ");
		roll.run("toggleAutoHold", {std::string("P1 Dial")}, error);
	}
	/* the dial bound in Controller Config, as Chimera does: a key for
	 * either end, the sensitivity, the pointer past a dead zone */
	{
		auto held = [&](const std::vector<std::string> &keys) {
			const int64_t end = inputs.size();
			session.run("seek", {end}, error);
			d.until([&] { return session.frame.get() == end; }, 20);
			/* an edit by hand ends recording, as Chimera's does */
			session.recordingMode.set(true);
			for (const std::string &k : keys) session.key(k, true);
			session.run("frameAdvance", {}, error);
			d.until([&] { return session.frame.get() == end + 1; }, 20);
			for (const std::string &k : keys) session.key(k, false);
			return dial(end);
		};
		RowModel &analog = *controls.rowLists()[2].model;
		CHECK(analog.rowCount() == 1 && analog.columnName(0) == "axis" && controls.axisGroups.get() == "[\"Player 1\"]");
		CHECK(controls.run("press", {std::string("positive"), int64_t{0}, std::string("L")}, error).has_value());
		controls.run("press", {std::string("negative"), int64_t{0}, std::string("H")}, error);
		controls.run("setAnalog", {int64_t{0}, std::string("mult"), 0.5}, error);
		std::string positive;
		double mult = 0;
		fromValue(analog.cell(0, 5), positive);
		fromValue(analog.cell(0, 3), mult);
		CHECK(positive == "L" && mult == 0.5 && session.analogBinds()[0].positive.empty());
		controls.run("save", {}, error);
		CHECK(session.analogBinds()[0].positive == "L" && controls.savedAnalog.get().find("\"P1 Dial\"") != std::string::npos);
		/* half the way to an end; both ends at once are no push, and the dial is left as the movie has it */
		CHECK(held({"L"}) == 50 && held({"H"}) == -50 && held({"L", "H"}) == 0 && held({}) == 0);
		/* the pointer, half way to the right, past a dead zone of a tenth: (0.5 - 0.1) / 0.9 of the way */
		controls.run("setAnalog", {int64_t{0}, std::string("value"), std::string("WMouse X")}, error);
		controls.run("setAnalog", {int64_t{0}, std::string("mult"), 1.0}, error);
		controls.run("setAnalog", {int64_t{0}, std::string("deadzone"), 0.1}, error);
		controls.run("save", {}, error);
		session.run("pointer", {int64_t{5000}, int64_t{0}}, error);
		CHECK(held({}) == 44);
		/* inside the dead zone it is left alone */
		session.run("pointer", {int64_t{800}, int64_t{0}}, error);
		CHECK(held({}) == 0);
		/* Flip Axis: the other way */
		controls.run("flip", {int64_t{0}}, error);
		controls.run("save", {}, error);
		session.run("pointer", {int64_t{5000}, int64_t{0}}, error);
		CHECK(held({}) == -44);
		/* kept in the control's range */
		controls.run("setAnalog", {int64_t{0}, std::string("mult"), -2.0}, error);
		controls.run("save", {}, error);
		session.run("pointer", {int64_t{10000}, int64_t{0}}, error);
		CHECK(held({}) == -100);
		/* bound to the pointer: Capture Mouse has something to capture for */
		CHECK(session.mouseBound.get());
		/* the pointer's axis caught again: how far it moves (RMouse), then where it is again, as Chimera's */
		CHECK(controls.run("caught", {int64_t{0}, std::string("WMouse X")}, error) == Value(std::string("RMouse X")));
		CHECK(controls.run("caught", {int64_t{0}, std::string("WMouse X")}, error) == Value(std::string("WMouse X")));
		CHECK(controls.run("caught", {int64_t{0}, std::string("WMouse X")}, error) == Value(std::string("RMouse X")));
		controls.run("setAnalog", {int64_t{0}, std::string("mult"), 1.0}, error);
		controls.run("setAnalog", {int64_t{0}, std::string("deadzone"), 0.0}, error);
		controls.run("save", {}, error);
		/* how far it moved since the last frame, read once, as Chimera's: 120
		 * pixels push it all the way at 100% (RelativeMouseSensitivity), and
		 * no further; the next frame has moved nothing */
		auto moved = [&](int64_t first, int64_t second) {
			const int64_t end = inputs.size();
			session.run("seek", {end}, error);
			d.until([&] { return session.frame.get() == end; }, 20);
			session.recordingMode.set(true);
			session.run("pointerMoved", {first, int64_t{0}}, error);
			session.run("pointerMoved", {second, int64_t{0}}, error);
			session.run("frameAdvance", {}, error);
			d.until([&] { return session.frame.get() == end + 1; }, 20);
			return dial(end);
		};
		CHECK(moved(36, 24) == 50);
		CHECK(moved(3000, 2000) == 100);
		CHECK(moved(-30, 0) == -25);
		/* the sensitivity: Controller Config's copy, kept by Save */
		CHECK(controls.run("edit", {}, error).has_value() && controls.mouseSensitivityCopy.get() == 100);
		controls.mouseSensitivityCopy.set(200);
		CHECK(controls.mouseSensitivity.get() == 100 && moved(30, 0) == 25);
		controls.run("save", {}, error);
		CHECK(controls.mouseSensitivity.get() == 200 && moved(30, 0) == 50);
		controls.mouseSensitivity.set(100);
		CHECK(held({}) == 0);
		controls.run("caught", {int64_t{0}, std::string("WMouse X")}, error);
		controls.run("setAnalog", {int64_t{0}, std::string("mult"), -2.0}, error);
		controls.run("setAnalog", {int64_t{0}, std::string("deadzone"), 0.1}, error);
		controls.run("save", {}, error);
		CHECK(!controls.run("setAnalog", {int64_t{0}, std::string("speed"), 1.0}, error) && error == "no field speed: value, mult or deadzone");
		CHECK(!controls.run("unbind", {int64_t{1}}, error) && error == "no analog control 1");
		/* Unbind!: the pointer no longer moves it, the keys still do */
		controls.run("unbind", {int64_t{0}}, error);
		controls.run("save", {}, error);
		CHECK(held({}) == 0 && held({"H"}) == 100);
		/* the package's again: nothing remembered */
		controls.run("loadDefaults", {}, error);
		controls.run("save", {}, error);
		CHECK(controls.savedAnalog.get() == "{}" && session.analogBinds()[0].positive.empty());
	}
	/* the wheel bound (issue 757): a notch is a one-frame press, a frame let go
	 * between two notches, and the movie keeps it as it keeps a key */
	{
		CHECK(controls.run("special", {std::string("normal"), int64_t{0}, std::string("WMouse WheelUp")}, error).has_value());
		CHECK(controls.run("special", {std::string("normal"), int64_t{1}, std::string("WMouse WheelDown")}, error).has_value());
		CHECK(!controls.run("special", {std::string("autofire"), int64_t{0}, std::string("WMouse WheelUp")}, error) &&
			error == "WMouse WheelUp is not a special binding");
		CHECK(controls.run("special", {std::string("positive"), int64_t{0}, std::string("WMouse WheelDown")}, error).has_value());
		controls.run("setAnalog", {int64_t{0}, std::string("mult"), 1.0}, error);
		controls.run("save", {}, error);
		/* a wheel binding is no reason to capture the pointer: Capture Mouse is for its movement */
		CHECK(!session.mouseBound.get());
		/* each frame's two buttons and the dial, as the movie has them, over n frames from the end */
		auto turned = [&](const std::vector<int64_t> &deltas, int n) {
			const int64_t end = inputs.size();
			session.run("seek", {end}, error);
			d.until([&] { return session.frame.get() == end; }, 20);
			session.recordingMode.set(true);
			for (int64_t delta : deltas) session.run("wheel", {delta}, error);
			for (int i = 0; i < n; i++) session.run("frameAdvance", {}, error);
			d.until([&] { return session.frame.get() == end + n; }, 20);
			std::string out;
			for (int64_t f = end; f < end + n; f++)
				out += std::string((inputs.at(f).low() & 1) ? "U" : ".") + ((inputs.at(f).low() >> 1 & 1) ? "D" : ".") +
					std::to_string(dial(f)) + " ";
			return out;
		};
		/* two notches up: pressed, let go, pressed, let go */
		CHECK(turned({240}, 5) == "U.0 ..0 U.0 ..0 ..0 ");
		/* a notch down, and a notch up turned at once: each its own button, on the same frame; the dial's key pushes it */
		CHECK(turned({-120, 120}, 3) == "UD100 ..0 ..0 ");
		/* a trackpad's small steps add up to a notch, and what is short of one waits */
		CHECK(turned({60, 30}, 2) == "..0 ..0 ");
		CHECK(turned({30}, 2) == "U.0 ..0 ");
		controls.run("loadDefaults", {}, error);
		controls.run("save", {}, error);
		CHECK(turned({120}, 2) == "..0 ..0 ");
	}
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

/* Controls rebound and remembered per core; hotkeys run, rebound and let
 * go; frame advance and rewind held; branch slots */
bool controlsAndHotkeys(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	/* edits before the current frame run the machine back to where it was */
	session.autoRestore.set(true);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	ControlsViewModel controls(d, session);
	HotkeysViewModel hotkeys(d);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get() && controls.core.get() == "Synth"; }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	RowModel &buttons = *controls.rowLists()[0].model;
	CHECK(buttons.columnName(3) == "keys" && buttons.columnName(4) == "packageKeys" && buttons.columnName(5) == "changed");
	auto text = [&](int64_t row, int32_t column) {
		std::string t;
		fromValue(buttons.cell(row, column), t);
		return t;
	};
	int64_t down = -1, a = -1;
	for (int64_t r = 0; r < buttons.rowCount(); r++)
	{
		if (text(r, 0) == "P1 Down") down = r;
		if (text(r, 0) == "P1 A") a = r;
	}
	CHECK(down >= 0 && a >= 0);
	if (down < 0 || a < 0) return false;
	/* Chimera's tabs and title: one player, so one tab */
	CHECK(text(down, 2) == "Player 1" && controls.buttonGroups.get() == "[\"Player 1\"]");
	CHECK(controls.groupOf("P1 Start") == "Player 1" && controls.groupOf("Power") == "Console");
	CHECK(controls.title.get() == session.controllerName() + " Configuration");
	const std::string packageKeys = text(down, 4);
	CHECK(text(down, 3) == packageKeys && packageKeys.find("Down") != std::string::npos);
	int64_t frame = 0;
	auto step = [&] {
		session.run("frameAdvance", {}, error);
		frame++;
		CHECK(d.until([&] { return session.frame.get() == frame; }, 20));
	};
	/* rebound on the window's copy: the machine has the old keys until Save */
	CHECK(controls.run("bind", {std::string("normal"), down, std::string("K")}, error).has_value());
	bool changed = false;
	fromValue(buttons.cell(down, 5), changed);
	CHECK(controls.editing.get() && text(down, 3) == "K" && changed && session.bindingTexts()[static_cast<size_t>(down)] == packageKeys);
	CHECK(controls.run("save", {}, error).has_value() && !controls.editing.get());
	/* K holds Down, and Down holds nothing */
	session.key("K", true);
	step();
	session.key("K", false);
	session.key("Down", true);
	step();
	session.key("Down", false);
	CHECK(inputs.at(0).low() == (uint64_t{1} << down) && inputs.at(1).low() == 0);
	/* what a key holds now, for the right click and the double click on the picture */
	CHECK(controls.run("hasBinding", {std::string("K")}, error) == Value(true) &&
		  controls.run("hasBinding", {std::string("WMouse R")}, error) == Value(false));
	/* a key kept by a button of a device the machine does not have holds nothing (a core's IsButtonActive:
	 * the right button of a mouse that is not plugged in must not take the right click from the menu) */
	{
		const std::vector<std::string> keys{"Z, J1 B1", "WMouse L", "WMouse R"};
		CHECK(ControlsViewModel::keyHoldsActiveButton(keys, {}, "WMouse R"));
		CHECK(ControlsViewModel::keyHoldsActiveButton(keys, {true, true, true}, "WMouse R"));
		CHECK(!ControlsViewModel::keyHoldsActiveButton(keys, {true, true, false}, "WMouse R"));
		CHECK(ControlsViewModel::keyHoldsActiveButton(keys, {true, true, false}, "WMouse L"));
		CHECK(ControlsViewModel::keyHoldsActiveButton(keys, {true, true, false}, "J1 B1"));
		CHECK(!ControlsViewModel::keyHoldsActiveButton(keys, {false, true, false}, "J1 B1"));
	}
	{
		json::Json all;
		CHECK(json::parse(controls.saved.get(), all, error) && all.find("Synth") != nullptr &&
			  all.find("Synth")->find("P1 Down") != nullptr && all.find("Synth")->find("P1 Down")->text == "K");
	}
	/* remembered when the machine starts again */
	session.run("restart", {}, error);
	CHECK(d.until([&] { return session.opens.get() == 2; }, 60));
	session.recordingMode.set(true);
	CHECK(session.bindingTexts()[static_cast<size_t>(down)] == "K");
	frame = session.frame.get();
	/* keys pressed in a box, as Chimera's: with Auto Tab one replaces the keys and the next box takes the next */
	auto press = [&](const char *key) {
		return controls.run("press", {std::string("normal"), down, std::string(key)}, error).value_or(Value());
	};
	CHECK(controls.autoTab.get() && press("J") == Value(true) && text(down, 3) == "J");
	/* without it, one more each, never twice, and the box keeps the focus */
	controls.autoTab.set(false);
	CHECK(press("K") == Value(false) && text(down, 3) == "J,K");
	press("K");
	CHECK(text(down, 3) == "J,K");
	/* never bound by a key: Alt+F4, and what only the arrow's menu gives */
	press("Alt+F4");
	press("WMouse L");
	CHECK(text(down, 3) == "J,K");
	CHECK(controls.run("special", {std::string("normal"), down, std::string("WMouse L")}, error).has_value() && text(down, 3) == "J,K,WMouse L");
	CHECK(!controls.run("special", {std::string("normal"), down, std::string("Q")}, error) && error == "Q is not a special binding");
	/* Escape empties the box */
	press("Escape");
	CHECK(text(down, 3).empty());
	controls.autoTab.set(true);
	/* Cancel lets the copy go */
	controls.run("cancel", {}, error);
	CHECK(!controls.editing.get() && text(down, 3) == "K" && session.bindingTexts()[static_cast<size_t>(down)] == "K");
	/* Load Defaults, then Save: the package's keys, nothing remembered */
	controls.run("loadDefaults", {}, error);
	CHECK(text(down, 3) == packageKeys && session.bindingTexts()[static_cast<size_t>(down)] == "K");
	controls.run("save", {}, error);
	CHECK(session.bindingTexts()[static_cast<size_t>(down)] == packageKeys && controls.saved.get() == "{}");
	/* Clear, then Save: no keys, remembered as none */
	controls.run("clear", {}, error);
	controls.run("save", {}, error);
	CHECK(text(down, 3).empty() && session.bindingTexts()[static_cast<size_t>(down)].empty() &&
		  controls.saved.get().find("\"P1 Down\": \"\"") != std::string::npos);
	controls.run("loadDefaults", {}, error);
	controls.run("save", {}, error);
	CHECK(controls.saved.get() == "{}");
	CHECK(!controls.run("bind", {std::string("normal"), int64_t{99}, std::string("K")}, error) && error == "no button 99");
	CHECK(!controls.run("bind", {std::string("analog"), down, std::string("K")}, error) &&
		  error == "no table analog: normal, autofire, positive or negative");
	/* an autofire key: its button pressed on the frame it goes down and every other frame after (on 1, off 1) */
	{
		RowModel &autofire = *controls.rowLists()[1].model;
		CHECK(controls.run("bind", {std::string("autofire"), a, std::string("Q")}, error).has_value());
		std::string q;
		fromValue(autofire.cell(a, 3), q);
		CHECK(q == "Q");
		controls.run("save", {}, error);
		CHECK(controls.savedAutofire.get().find("\"P1 A\": \"Q\"") != std::string::npos && session.autofireTexts()[static_cast<size_t>(a)] == "Q");
		const int64_t first = frame;
		session.key("Q", true);
		for (int i = 0; i < 5; i++) step();
		session.key("Q", false);
		step();
		std::string pattern;
		for (int64_t f = first; f < first + 6; f++) pattern += (inputs.at(f).low() >> a & 1) != 0 ? "1" : "0";
		CHECK(pattern == "101010");
		controls.run("loadDefaults", {}, error);
		controls.run("save", {}, error);
		CHECK(controls.savedAutofire.get() == "{}");
	}
	/* hotkeys: run, repeat ignored, let go, rebound, back */
	int downs = 0, ups = 0;
	hotkeys.add("General", "Frame Advance", "F", [&](bool isDown) { (isDown ? downs : ups)++; });
	hotkeys.add("General", "Rewind", "Shift+R", [&](bool) {});
	CHECK(hotkeys.key("F", true) && downs == 1);
	CHECK(!hotkeys.key("F", true) && downs == 1);
	CHECK(hotkeys.key("F", false) && ups == 1);
	CHECK(!hotkeys.key("R", true) && !hotkeys.key("Shift+F", true));
	/* every action's keys, for the menus to show */
	CHECK(hotkeys.bound.get() == "{\"Frame Advance\": \"F\", \"Rewind\": \"Shift+R\"}");
	/* Configure Hotkeys works on a copy: the keys change when it is saved */
	CHECK(hotkeys.run("bind", {std::string("Frame Advance"), std::string("G")}, error).has_value());
	CHECK(hotkeys.editing.get() && hotkeys.bound.get() == "{\"Frame Advance\": \"F\", \"Rewind\": \"Shift+R\"}");
	CHECK(hotkeys.run("save", {}, error).has_value() && !hotkeys.editing.get());
	CHECK(hotkeys.bound.get() == "{\"Frame Advance\": \"G\", \"Rewind\": \"Shift+R\"}");
	/* the window opened again starts from the keys as they are, not Chimera's */
	{
		hotkeys.run("edit", {}, error);
		std::string k;
		fromValue(hotkeys.rowLists()[0].model->cell(0, 2), k);
		CHECK(k == "G");
		hotkeys.run("cancel", {}, error);
	}
	CHECK(!hotkeys.key("F", true) && hotkeys.key("G", true) && downs == 2);
	hotkeys.key("G", false);
	CHECK(hotkeys.saved.get().find("\"G\"") != std::string::npos);
	/* a key let go after its action was rebound still lets the action go */
	hotkeys.key("G", true);
	hotkeys.run("defaults", {std::string("General")}, error);
	hotkeys.run("save", {}, error);
	CHECK(hotkeys.key("G", false) && ups == 3);
	CHECK(hotkeys.saved.get() == "{}" && hotkeys.key("F", true));
	hotkeys.key("F", false);
	CHECK(!hotkeys.run("bind", {std::string("Fly"), std::string("Z")}, error) && error == "no action Fly");
	/* listed in Chimera's order, whatever the order they were added in; the tabs as Chimera's */
	hotkeys.add("TAStudio", "Add Branch", "Alt+Insert", [](bool) {});
	hotkeys.add("General", "Pause", "Pause", [](bool) {});
	{
		RowModel &list = *hotkeys.rowLists()[0].model;
		std::string names;
		for (int64_t r = 0; r < list.rowCount(); r++)
		{
			std::string n;
			fromValue(list.cell(r, 1), n);
			names += n + "|";
		}
		CHECK(names == "Frame Advance|Rewind|Pause|Add Branch|" && hotkeys.groups.get() == "[\"General\", \"TAStudio\"]");
		auto keysOf = [&](int64_t r) {
			std::string k;
			fromValue(list.cell(r, 2), k);
			return k;
		};
		/* keys pressed in a box: with Auto Tab one replaces the keys and the next box takes the next */
		CHECK(hotkeys.run("press", {std::string("Pause"), std::string("Ctrl+K")}, error) == Value(true) && keysOf(2) == "Ctrl+K");
		hotkeys.autoTab.set(false);
		CHECK(hotkeys.run("press", {std::string("Pause"), std::string("J")}, error) == Value(false) && keysOf(2) == "Ctrl+K,J");
		hotkeys.run("press", {std::string("Pause"), std::string("Escape")}, error);
		CHECK(keysOf(2).empty());
		hotkeys.autoTab.set(true);
		/* a tab cleared, then the copy let go */
		hotkeys.run("clear", {std::string("General")}, error);
		CHECK(keysOf(0).empty() && keysOf(1).empty() && keysOf(3) == "Alt+Insert");
		hotkeys.run("cancel", {}, error);
		CHECK(keysOf(0) == "F" && keysOf(2) == "Pause" && hotkeys.saved.get() == "{}");
		/* Find: a name in any case, its tab; and what is typed so far suggests names */
		CHECK(hotkeys.run("find", {std::string("add BRANCH ")}, error) == Value(std::string("{\"action\": \"Add Branch\", \"group\": \"TAStudio\"}")));
		CHECK(hotkeys.run("find", {std::string("Fly")}, error) == Value(std::string()));
		CHECK(hotkeys.run("suggest", {std::string("r")}, error) == Value(std::string("[{\"action\": \"Rewind\", \"label\": \"Rewind\"}]")));
	}
	const int before = downs;
	hotkeys.run("run", {std::string("Frame Advance")}, error);
	CHECK(downs == before + 1);

	/* frame advance held: a frame, then after half a second it runs on until let go */
	const int64_t start = session.frame.get();
	session.holdFrameAdvance(true);
	CHECK(d.until([&] { return session.frame.get() == start + 1; }, 10));
	d.until([] { return false; }, 0.25);
	CHECK(session.frame.get() == start + 1 && !session.running.get());
	CHECK(d.until([&] { return session.running.get() && session.frame.get() > start + 3; }, 5));
	session.holdFrameAdvance(false);
	CHECK(d.until([&] { return !session.running.get(); }, 5));
	d.until([] { return false; }, 0.2);
	const int64_t stopped = session.frame.get();
	d.until([] { return false; }, 0.3);
	CHECK(session.frame.get() == stopped);
	/* rewind held: a frame back at once, then on back */
	session.holdRewind(true);
	CHECK(d.until([&] { return session.frame.get() == stopped - 1; }, 10));
	CHECK(d.until([&] { return session.frame.get() < stopped - 3; }, 5));
	session.holdRewind(false);
	d.until([] { return false; }, 0.2);
	const int64_t back = session.frame.get();
	d.until([] { return false; }, 0.3);
	CHECK(session.frame.get() == back && back >= 0);
	/* frame advance held until it runs (muted: Mute Frame Advance), rewind pressed while it is still
	 * held, and frame advance let go first: once the machine plays again, its sound is heard. The
	 * mute stayed on until frame advance was pressed again (issue 718, found on the way) */
	if (session.sound.get() == "Sound on")
	{
		session.holdFrameAdvance(true);
		CHECK(d.until([&] { return session.running.get(); }, 5));
		session.holdRewind(true);
		CHECK(d.until([&] { return !session.running.get(); }, 5));
		session.holdFrameAdvance(false);
		session.holdRewind(false);
		d.until([] { return false; }, 0.2);
		session.run("play", {}, error);
		const int64_t playFrom = session.frame.get();
		CHECK(d.until([&] { return session.frame.get() > playFrom + 10; }, 10));
		const int64_t heard = session.soundQueued.get();
		CHECK(d.until([&] { return session.frame.get() > playFrom + 40 && session.soundQueued.get() > heard; }, 10));
		std::printf("sound after frame advance and rewind: %lld pairs, then %lld\n", static_cast<long long>(heard),
			static_cast<long long>(session.soundQueued.get()));
		session.run("pause", {}, error);
		CHECK(d.until([&] { return !session.running.get(); }, 5));
	}
	else
		std::printf("SKIP the sound after frame advance and rewind: %s\n", session.sound.get().c_str());
	/* fast forward: faster than the machine's own rate while held */
	session.run("play", {}, error);
	session.holdFastForward(true);
	const int64_t fastFrom = session.frame.get();
	d.until([] { return false; }, 0.5);
	session.holdFastForward(false);
	session.run("pause", {}, error);
	CHECK(session.frame.get() - fastFrom > 45);

	/* branch slots: saved into, over, and a new one past the last */
	CHECK(branches.run("saveSlot", {int64_t{0}}, error).has_value() && branches.count.get() == 1);
	CHECK(d.until([&] { return branches.made.get() == 1; }, 20));
	/* its picture, shown at no side longer than the setting, never grown */
	{
		Picture::Frame shown;
		CHECK(branches.run("preview", {int64_t{0}}, error) == Value(true) && branches.previewing.get() == 0);
		CHECK(branches.preview.takeIfNewer(0, shown) && shown.width > 0);
		const double h = shown.height, w = shown.height * shown.aspect();
		const int64_t most = std::max(branches.previewWidth.get(), branches.previewHeight.get());
		CHECK(most == std::min<int64_t>(320, static_cast<int64_t>(std::max(w, h) + 0.5)));
		branches.previewSide.set(100);
		branches.run("preview", {int64_t{0}}, error);
		CHECK(std::max(branches.previewWidth.get(), branches.previewHeight.get()) == 100);
		CHECK(std::abs(static_cast<double>(branches.previewWidth.get()) / branches.previewHeight.get() - w / h) < 0.02);
		branches.previewSide.set(10);
		CHECK(branches.previewSide.get() == 64);
		branches.previewSide.set(320);
		CHECK(branches.run("preview", {int64_t{-1}}, error) == Value(false) && branches.previewing.get() == -1);
	}
	session.run("frameAdvance", {}, error);
	const int64_t later = session.frame.get() + 1;
	CHECK(d.until([&] { return session.frame.get() == later; }, 20));
	CHECK(branches.run("saveSlot", {int64_t{0}}, error).has_value() && branches.count.get() == 1);
	/* no frame shown until the machine has made it, so it never changes once shown (issue 679) */
	CHECK(branches.rowLists()[0].model->cell(0, 1) == Value());
	CHECK(d.until([&] { return branches.made.get() == 2; }, 20));
	int64_t slotFrame = -1;
	std::string slotName;
	fromValue(branches.rowLists()[0].model->cell(0, 1), slotFrame);
	fromValue(branches.rowLists()[0].model->cell(0, 0), slotName);
	CHECK(slotFrame == later && slotName == "Branch 1");
	CHECK(branches.run("saveSlot", {int64_t{5}}, error).has_value() && branches.count.get() == 2);
	CHECK(d.until([&] { return branches.made.get() == 3; }, 20));
	/* Chimera's branch undo: an update taken back puts the old one back */
	auto branchFrame = [&](int64_t i) {
		int64_t f = -1;
		fromValue(branches.rowLists()[0].model->cell(i, 1), f);
		return f;
	};
	auto branchName = [&](int64_t i) {
		std::string n;
		fromValue(branches.rowLists()[0].model->cell(i, 0), n);
		return n;
	};
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == later + 1; }, 20));
	CHECK(branches.run("saveSlot", {int64_t{0}}, error).has_value() && branches.undoText.get() == "Undo Branch Update");
	CHECK(d.until([&] { return branches.made.get() == 4 && branchFrame(0) == later + 1; }, 20));
	CHECK(branches.run("undo", {}, error).has_value() && branchFrame(0) == later && branches.status.get() == "Branch Update canceled");
	CHECK(!branches.run("undo", {}, error) && error == "nothing to undo");
	/* a text edit, and a removal, taken back */
	CHECK(branches.run("rename", {int64_t{0}, std::string("renamed")}, error).has_value() && branchName(0) == "renamed");
	CHECK(branches.run("undo", {}, error).has_value() && branchName(0) == "Branch 1");
	CHECK(branches.run("remove", {int64_t{1}}, error).has_value() && branches.count.get() == 1);
	CHECK(branches.run("undo", {}, error).has_value() && branches.count.get() == 2 && branchName(1) == "Branch 2");
	/* Jump To: the machine on the branch's frame, the movie left as it is */
	const int64_t length = inputs.size();
	CHECK(branches.run("jumpTo", {int64_t{0}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == later; }, 20) && inputs.size() == length);
	/* a load taken back: the run as it was before it */
	session.run("seek", {int64_t{2}}, error);
	CHECK(d.until([&] { return session.frame.get() == 2; }, 20));
	roll.run("paint", {int64_t{1}, int64_t{1}, int64_t{6}, true}, error);
	const std::string beforeLoad = inputs.text();
	const int64_t loads = branches.loads.get();
	CHECK(branches.run("load", {int64_t{0}}, error).has_value() && branches.undoText.get() == "Undo Branch Load");
	CHECK(d.until([&] { return branches.loads.get() == loads + 1 && session.frame.get() == later; }, 20));
	CHECK(inputs.text() != beforeLoad);
	CHECK(branches.run("undo", {}, error).has_value());
	CHECK(d.until([&] { return branches.status.get() == "Branch Load canceled"; }, 20));
	CHECK(session.frame.get() == 2 && inputs.text() == beforeLoad);
	/* the hotkeys' Delete Branch takes the one picked */
	branches.selected.set(1);
	CHECK(branches.run("remove", {branches.selected.get()}, error).has_value() && branches.count.get() == 1 && branches.selected.get() == 0);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

/* The Greenzone box: read from TAStudio's part of the project, given to
 * the engine, saved back without disturbing the rest of that part */
bool greenzoneChoice(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-gzbox-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	std::string error;
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	const fs::path project = dir / "g.chimeraProject";
	session.run("saveProject", {project.string()}, error);
	CHECK(d.until([&] { return session.projectPath.get() == project.string() && session.hasProject.get(); }, 20));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* a part made here holds the window's settings and no type name */
	{
		json::Json p;
		CHECK(json::parse(projectPart(project, "project.json"), p, error));
		const json::Json *o = p.find("tastudio") != nullptr ? p.find("tastudio")->find("o") : nullptr;
		CHECK(o != nullptr && o->find("$type") == nullptr && o->find("GreenzonePeriod") != nullptr &&
			  o->find("GreenzonePeriod")->number() == 1);
	}
	/* TAStudio's part as Chimera writes it, with a choice of 5 and another setting */
	{
		json::Json o, tastudio;
		o.kind = tastudio.kind = json::Json::Kind::Object;
		o.members.emplace_back("HorizontalOrientation", json::Json::boolean_(true));
		o.members.emplace_back("GreenzonePeriod", json::Json::integer(5));
		tastudio.members.emplace_back("o", o);
		/* in place of the part the save wrote */
		const char *err = nullptr;
		ce_project *p = ce_project_open(project.string().c_str(), &err);
		CHECK(p != nullptr);
		if (p != nullptr)
		{
			CHECK(ce_project_set_tastudio_text(p, json::write(tastudio).c_str(), &err) == 0);
			CHECK(ce_project_save(p, project.string().c_str(), &err) == 0);
			ce_project_free(p);
		}
	}
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session.isOpen.get() && session.greenzonePeriod.get() == 5; }, 60));
	auto advance = [&](int n) {
		const int64_t to = session.frame.get() + n;
		for (int i = 0; i < n; i++) session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == to; }, 30));
		d.until([] { return false; }, 0.1);
	};
	/* a marker set on the frame the machine stands on, between the
	 * multiples of five, has its state at once, not once the frame is
	 * played again (issue 578) */
	{
		advance(static_cast<int>((5 - session.frame.get() % 5) % 5) + 2);
		const int64_t here = session.frame.get();
		session.watchStates(here, 1);
		d.until([] { return false; }, 0.2);
		CHECK(here % 5 != 0 && !session.hasState(here));
		session.setMarkers({Marker{here, "here", true}});
		session.watchStates(here - 1, 2);
		CHECK(d.until([&] { return session.hasState(here); }, 10));
	}
	/* one in five: twenty frames store few states; every frame: many more */
	const int64_t s0 = session.greenzoneStates.get();
	advance(20);
	const int64_t fifths = session.greenzoneStates.get() - s0;
	session.greenzonePeriod.set(1);
	advance(20);
	const int64_t every = session.greenzoneStates.get() - s0 - fifths;
	CHECK(fifths <= 6 && every >= 15);
	/* none: nothing more is stored */
	session.greenzonePeriod.set(0);
	const int64_t before = session.greenzoneStates.get();
	advance(10);
	CHECK(session.greenzoneStates.get() == before);
	/* saved into TAStudio's part, the rest of it as it was */
	session.run("saveProject", {std::string()}, error);
	CHECK(d.until([&] { return session.status.get().rfind("Saved", 0) == 0; }, 20));
	{
		json::Json p;
		CHECK(json::parse(projectPart(project, "project.json"), p, error));
		const json::Json *o = p.find("tastudio") != nullptr ? p.find("tastudio")->find("o") : nullptr;
		CHECK(o != nullptr && o->find("GreenzonePeriod") != nullptr && o->find("GreenzonePeriod")->number() == 0 &&
			  o->find("HorizontalOrientation") != nullptr && o->find("HorizontalOrientation")->boolean);
	}
	/* cycled: every frame, every N, none */
	session.run("cycleGreenzone", {}, error);
	CHECK(session.greenzonePeriod.get() == 1);
	session.greenzoneEvery.set(4);
	session.run("cycleGreenzone", {}, error);
	CHECK(session.greenzonePeriod.get() == 4);
	session.run("cycleGreenzone", {}, error);
	CHECK(session.greenzonePeriod.get() == 0);
	/* a game alone starts on every frame */
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get() && session.greenzonePeriod.get() == 1; }, 60));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* Rerecords, counted as Chimera's TAStudio counts them: an edit over frames
 * the machine has stored states past counts one, a stroke counts once
 * however many cells it crosses, frames added at the end count none, a
 * branch loaded over the movie counts one; the count is kept with the
 * project and over a restart. */
/* TAStudio's right button held and the wheel turned: a frame a notch; the
 * first notch of a hold from the frame the machine is on, the next on from
 * where the last was going (reported 2026-10-28: a new hold went on from an
 * old hold's frame) */
bool wheelSeek(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	for (int i = 0; i < 30; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 30; }, 20));
	/* a hold: three notches up, then one down before the machine is there */
	CHECK(session.run("wheelSeek", {int64_t{3}, true}, error) == Value(int64_t{27}));
	CHECK(session.run("wheelSeek", {int64_t{-1}, false}, error) == Value(int64_t{28}));
	CHECK(d.until([&] { return session.frame.get() == 28; }, 20));
	/* the machine moved another way, then a new hold */
	session.run("seek", {int64_t{15}}, error);
	CHECK(d.until([&] { return session.frame.get() == 15; }, 20));
	CHECK(session.run("wheelSeek", {int64_t{1}, true}, error) == Value(int64_t{14}));
	CHECK(d.until([&] { return session.frame.get() == 14; }, 20));
	CHECK(session.run("wheelSeek", {int64_t{20}, false}, error) == Value(int64_t{0}));
	CHECK(d.until([&] { return session.frame.get() == 0; }, 20));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

bool rerecordCount(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-rerecords-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	/* edits before the current frame run the machine back to where it was */
	session.autoRestore.set(true);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	std::string error;
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	for (int i = 0; i < 10; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 10; }, 20));
	auto settle = [&] { d.until([] { return false; }, 0.2); };
	settle();
	CHECK(session.rerecords.get() == 0);
	/* an edit over played frames */
	roll.run("toggle", {int64_t{2}, int64_t{4}}, error);
	CHECK(d.until([&] { return session.rerecords.get() == 1 && session.frame.get() == 10; }, 20));
	/* a stroke: pressed on one cell, dragged over three more */
	roll.run("press", {int64_t{3}, int64_t{5}}, error);
	for (int64_t f = 4; f <= 6; f++)
	{
		settle();
		roll.run("drag", {f, int64_t{5}}, error);
	}
	settle();
	CHECK(session.rerecords.get() == 2);
	/* frames added at the end redo nothing */
	roll.run("fill", {int64_t{20}}, error);
	roll.run("paint", {int64_t{15}, int64_t{18}, int64_t{1}, true}, error);
	settle();
	CHECK(session.rerecords.get() == 2);
	/* undoing an edit over played frames is one */
	roll.run("undo", {}, error);
	roll.run("undo", {}, error);
	roll.run("undo", {}, error);
	settle();
	CHECK(session.rerecords.get() == 3);
	/* a branch loaded over the movie */
	CHECK(branches.run("create", {std::string("b")}, error).has_value());
	CHECK(d.until([&] { return branches.made.get() == 1; }, 20));
	roll.run("toggle", {int64_t{1}, int64_t{0}}, error);
	CHECK(d.until([&] { return session.rerecords.get() == 4 && session.frame.get() == 10; }, 20));
	branches.run("load", {int64_t{0}}, error);
	CHECK(d.until([&] { return branches.loads.get() == 1; }, 20));
	settle();
	CHECK(session.rerecords.get() == 5);
	/* kept over a restart, and with the project */
	session.run("restart", {}, error);
	CHECK(d.until([&] { return session.opens.get() == 2; }, 60));
	settle();
	CHECK(session.rerecords.get() == 5);
	const fs::path project = dir / "walker.chimeraProject";
	session.run("saveProject", {project.string()}, error);
	CHECK(d.until([&] { return session.projectPath.get() == project.string() && session.hasProject.get(); }, 20));
	{
		const std::string text = projectPart(project, "project.json");
		const size_t at = text.find("\"rerecords\"");
		CHECK(at != std::string::npos && std::atoi(text.c_str() + text.find(':', at) + 1) == 5);
	}
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session.isOpen.get() && session.projectPath.get() == project.string(); }, 60));
	settle();
	CHECK(session.rerecords.get() == 5);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* TAStudio's recording mode, as Chimera's: a project opens read only; the
 * keys held then reach the movie only past its end, and only through
 * autohold; recording replaces each frame played with what is held, a
 * Record Frame step of the undo history each, the frames of a run one
 * step; undo or an edit by hand ends recording, a script's edit does not */
bool recordingMode(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-recording-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	/* the project is known once the machine says it is open, and recording
	 * turned on then stays on (review, 2026-10-26: the project's arrival,
	 * posted after, turned it off again) */
	bool projectAtOpen = false;
	{
		Connection atOpen = session.isOpen.changed.connect([&] {
			if (!session.isOpen.get()) return;
			projectAtOpen = session.hasProject.get();
			session.recordingMode.set(true);
		});
		openGame(session, package, (dir / "walker.testrom").string(), error);
		CHECK(d.until([&] { return session.isOpen.get() && session.buttonNames().size() == 8; }, 60));
		d.until([] { return false; }, 0.3);
	}
	CHECK(projectAtOpen && session.recordingMode.get());
	session.recordingMode.set(false);
	const fs::path project = dir / "walker.chimeraProject";
	CHECK(session.run("saveProject", {project.string()}, error).has_value());
	CHECK(d.until([&] { return session.projectPath.get() == project.string() && session.hasProject.get(); }, 20));
	CHECK(!session.recordingMode.get());
	const std::vector<std::string> &names = session.buttonNames();
	const auto downAt = std::find(names.begin(), names.end(), "P1 Down");
	CHECK(downAt != names.end() && names[4] == "P1 A");
	if (downAt == names.end()) return false;
	const uint64_t down = uint64_t{1} << (downAt - names.begin()), a = uint64_t{1} << 4;
	auto settle = [&] { d.until([] { return false; }, 0.2); };
	auto advance = [&](int n) {
		const int64_t to = session.frame.get() + n;
		for (int i = 0; i < n; i++) session.run("frameAdvance", {}, error);
		return d.until([&] { return session.frame.get() == to; }, 20);
	};
	auto seek = [&](int64_t f) {
		session.run("seek", {f}, error);
		return d.until([&] { return session.frame.get() == f && !session.running.get(); }, 20);
	};
	RowModel *history = nullptr;
	for (const auto &r : roll.rowLists())
		if (r.name == "history") history = r.model;
	CHECK(history != nullptr);
	if (history == nullptr) return false;
	auto stepName = [&](int64_t i) {
		std::string n;
		fromValue(history->cell(i, 0), n);
		return n;
	};
	/* read only: Down held, the movie grows by empty frames */
	session.key("Down", true);
	CHECK(advance(5));
	settle();
	CHECK(inputs.size() == 5);
	for (int64_t f = 0; f < 5; f++) CHECK(inputs.at(f).low() == 0);
	/* past the end autohold still reaches it */
	session.run("toggleAutohold", {std::string("P1 A")}, error);
	CHECK(advance(2));
	settle();
	CHECK(inputs.size() == 7 && inputs.at(5).low() == a && inputs.at(6).low() == a);
	session.run("toggleAutohold", {std::string("P1 A")}, error);
	/* within the movie the frames are played as they are */
	roll.run("toggle", {int64_t{2}, int64_t{4}}, error);
	CHECK(seek(0));
	CHECK(advance(4));
	settle();
	CHECK(inputs.at(1).low() == 0 && inputs.at(2).low() == a && inputs.at(3).low() == 0);
	/* recording: a frame played becomes what is held, Down; frame 2's A goes */
	CHECK(seek(2));
	CHECK(roll.run("clearHistory", {}, error).has_value() && history->rowCount() == 0);
	session.run("toggleRecording", {}, error);
	CHECK(session.recordingMode.get());
	CHECK(advance(2));
	settle();
	CHECK(inputs.at(2).low() == down && inputs.at(3).low() == down);
	CHECK(history->rowCount() == 2 && stepName(0) == "Record Frame: 2" && stepName(1) == "Record Frame: 3");
	/* the frames a run records are one step, over the movie and past its end */
	session.run("play", {}, error);
	CHECK(d.until([&] { return session.frame.get() >= 12; }, 10));
	session.run("pause", {}, error);
	CHECK(d.until([&] { return !session.running.get(); }, 5));
	settle();
	CHECK(inputs.size() >= 12 && inputs.at(5).low() == down && inputs.at(11).low() == down);
	CHECK(history->rowCount() == 3 && stepName(2) == "Record Frame: 4");
	/* undone at once: frames 4 to 6 as they were, the movie its 7 frames; and recording is over */
	roll.run("undo", {}, error);
	settle();
	CHECK(inputs.size() == 7 && inputs.at(4).low() == 0 && inputs.at(5).low() == a && inputs.at(6).low() == a && inputs.at(3).low() == down);
	CHECK(!session.recordingMode.get());
	/* a script's edit leaves recording on, an edit by hand ends it */
	session.run("toggleRecording", {}, error);
	roll.scriptEditing.set(true);
	roll.run("toggle", {int64_t{1}, int64_t{4}}, error);
	roll.scriptEditing.set(false);
	CHECK(session.recordingMode.get() && inputs.at(1).low() == a);
	roll.run("toggle", {int64_t{1}, int64_t{4}}, error);
	CHECK(!session.recordingMode.get() && inputs.at(1).low() == 0);
	/* a project opened is read only */
	session.run("toggleRecording", {}, error);
	session.key("Down", false);
	session.run("saveProject", {}, error);
	CHECK(d.until([&] { return !session.unsaved.get(); }, 20));
	CHECK(session.recordingMode.get());
	const int64_t opens = session.opens.get();
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session.opens.get() > opens && session.isOpen.get() && session.projectPath.get() == project.string(); }, 60));
	CHECK(d.until([&] { return !session.recordingMode.get(); }, 20));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return true;
}

/* the roll's thick lines between players' columns (reported 2026-10-28:
 * they fell at fixed places): a player's group starts at its first column
 * shown and ends after its last; the console's columns are a group too;
 * hidden columns are passed over. Each column's player is the core's to say
 * (ce_session_player_of); here they are given. */
/* RAM Search's copies of a domain with no pointer (issue 568): only the pages
 * a list still reads are copied again after each frame, those side by side
 * in one read of the core */
void pageCache()
{
	PageCache cache;
	int64_t calls = 0, bytes = 0;
	/* a domain of 8 MiB whose every byte is its page's number */
	const PageCache::Read core = [&](int64_t offset, uint8_t *buf, int64_t len) {
		calls++;
		bytes += len;
		if (offset + len > 8 * 1024 * 1024) return int64_t{-1};
		for (int64_t i = 0; i < len; i++) buf[i] = static_cast<uint8_t>((offset + i) / PageCache::kPage);
		return len;
	};
	auto copy = [&] {
		calls = bytes = 0;
		return cache.copy(core);
	};
	uint8_t b[8] = {};
	/* a list scrolled through a thousand pages: each asked for once, read as zeros until copied */
	for (int64_t page = 0; page < 1000; page++) CHECK(cache.read(page * PageCache::kPage + 5, b, 1) && b[0] == 0);
	CHECK(!cache.read(5, b, 1));
	CHECK(copy() && cache.kept() == 1000);
	/* side by side: one read of the core for all of them */
	CHECK(calls == 1 && bytes == 1000 * PageCache::kPage);
	CHECK(!cache.read(7 * PageCache::kPage, b, 2) && b[0] == 7 && b[1] == 7);
	/* the list comes back to the start and shows one page: the others stop being read from the core after a second's frames */
	for (uint64_t i = 0; i <= PageCache::kKeptCopies; i++)
	{
		cache.read(2 * PageCache::kPage, b, 4);
		copy();
	}
	std::printf("page cache: %lld bytes read from the core a frame once a list shows one page of a thousand\n", static_cast<long long>(bytes));
	CHECK(cache.kept() == 1 && calls == 1 && bytes == PageCache::kPage);
	CHECK(!cache.read(2 * PageCache::kPage + 1, b, 1) && b[0] == 2);
	/* a page past the domain's end in a run: the others are still read, it reads as zeros */
	cache.clear();
	const int64_t last = 8 * 1024 * 1024 / PageCache::kPage - 1;
	cache.read(last * PageCache::kPage, b, 1);
	cache.read((last + 1) * PageCache::kPage, b, 1);
	CHECK(copy());
	CHECK(!cache.read(last * PageCache::kPage, b, 1) && b[0] == static_cast<uint8_t>(last));
	b[0] = 1;
	CHECK(!cache.read((last + 1) * PageCache::kPage, b, 1) && b[0] == 0);
}

void playerEdges()
{
	using P = PianoRollViewModel;
	/* QuickerNES's pad: ABsSUDLR, one player */
	std::vector<bool> edges = P::playerEdges({1, 1, 1, 1, 1, 1, 1, 1}, {});
	CHECK(edges == std::vector<bool>({true, false, false, false, false, false, false, false, true}));
	/* Reset, Power, P1 A, P1 B, P2 A, P2 B, then an axis of player 1's */
	const std::vector<int32_t> two{0, 0, 1, 1, 2, 2, 1};
	edges = P::playerEdges(two, {});
	CHECK(edges == std::vector<bool>({true, false, true, false, true, false, true, true}));
	/* Power and P1 B hidden */
	edges = P::playerEdges(two, {true, false, true, false, true, true, true});
	CHECK(edges == std::vector<bool>({true, false, true, false, true, false, true, true}));
	/* P1 A and P1 B hidden: the console meets player 2 */
	edges = P::playerEdges(two, {true, true, false, false, true, true, true});
	CHECK(edges == std::vector<bool>({true, false, false, false, true, false, true, true}));
	CHECK(P::playerEdges({}, {}) == std::vector<bool>({false}));
}

/* Frozen addresses, as Chimera's freezes and as the owner decided
 * (2026-10-24): the engine writes them before every frame, its replays
 * included, for this session only; they stay for the same game run again,
 * go for another game and when the game is closed, and are switched off
 * (not removed) when the machine stops */
/* The frame numbers' colour (owner, 2026-10-24): Set Colors' Frame# Column on
 * a frame the greenzone holds, lag or not; the wash on the current frame and on
 * a frame not run as it stands */
void frameColumnColours()
{
	CHECK(std::string(PianoRollViewModel::frameColumnRole(false, true, false)) == "TasGreenZone");
	CHECK(std::string(PianoRollViewModel::frameColumnRole(false, true, true)) == "TasLagZone");
	CHECK(std::string(PianoRollViewModel::frameColumnRole(true, true, false)) == "TasFrameColumnWash");
	CHECK(std::string(PianoRollViewModel::frameColumnRole(false, false, true)) == "TasFrameColumnWash");
}

/* Scripts run on the machine's thread, before and after every frame, as
 * Chimera's do, and reach the view models by waiting on the window (owner,
 * 2026-10-24): with the machine running as fast as it goes, a script's
 * OnFrameEnd function sees every frame, one after another, and what it holds
 * in OnFrameStart is that frame's input; its reads of memory and of the
 * window's view models answer on the way */
/* The scripts' turns replaced while one of them waits on the window, as the
 * window does when it closes while a script asks it for something: the
 * replacement waits until that turn is over. It was done from inside the
 * wait, and the turn running was freed under it (a crash at the window's
 * exit, 2026-10-27). What the turn finds after its wait is kept outside it,
 * in these, so a turn freed early reads none of its own */
static std::atomic<bool> turnArmed{false}, turnEntered{false}, turnAlive{false}, turnFinished{false};
static std::weak_ptr<int> turnOwnPart;

bool turnsReplacedWhileOneRuns(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	auto part = std::make_shared<int>(1);
	turnOwnPart = part;
	session.setScriptTurns({}, [&session, part = std::move(part)] {
		if (!turnArmed.exchange(false)) return;
		turnEntered = true;
		session.onWindowWait([] {});
		turnAlive = !turnOwnPart.expired();
		turnFinished = true;
	});
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	turnArmed = true;
	session.run("play", {}, error);
	/* the window not answering yet: the turn waits on it */
	const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
	while (!turnEntered && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(2));
	CHECK(turnEntered.load());
	/* another thread replaces the turns, and is not let through while the turn waits */
	std::atomic<bool> replaced{false};
	std::thread other([&] {
		session.setScriptTurns({}, {});
		replaced = true;
	});
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	CHECK(!replaced.load());
	/* the window answers: the turn ends whole, then the turns are replaced */
	CHECK(d.until([&] { return replaced.load(); }, 30));
	other.join();
	CHECK(turnFinished.load() && turnAlive.load());
	session.run("pause", {}, error);
	CHECK(d.until([&] { return !session.running.get(); }, 5));
	return true;
}

bool scriptsOnMachine(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	LuaBridge lua;
	lua.add(session);
	std::vector<std::string> lines;
	lua.onLog = [&](const std::string &l) { lines.push_back(l); };
	lua.toScripts = [&session](const std::function<void()> &job) { return session.onMachineThreadWait(job); };
	lua.toWindow = [&session](const std::function<void()> &job) { return session.onWindowWait(job); };
	session.setScriptTurns([&lua] { lua.frameStart(); }, [&lua] { lua.frameDone(); });
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	CHECK(lua.run(R"(
seen, gaps, bytes, system = {}, 0, 0, ""
event.onframestart(function() joypad.set({["P1 A"] = emu.framecount() % 3 == 0}) end)
event.onframeend(function()
	local f = emu.framecount()
	if #seen > 0 and f ~= seen[#seen] + 1 then gaps = gaps + 1 end
	seen[#seen + 1] = f
	bytes = bytes + memory.readbyte(f % 64, "RAM")
	system = emu.getcorename()
end)
)", "every-frame", error));
	session.unthrottled.set(true);
	const int64_t from = session.frame.get();
	session.run("play", {}, error);
	CHECK(d.until([&] { return session.frame.get() >= from + 600; }, 60));
	session.run("pause", {}, error);
	CHECK(d.until([&] { return !session.running.get(); }, 5));
	d.until([] { return false; }, 0.2);
	const int64_t to = session.frame.get();
	CHECK(to - from >= 600);
	/* every frame, in order */
	CHECK(lua.run("print(#seen, seen[1], seen[#seen], gaps, system ~= '', bytes >= 0)", "count", error));
	CHECK(!lines.empty() && lines.back() == std::to_string(to - from) + "\t" + std::to_string(from + 1) + "\t" + std::to_string(to) +
		"\t0\tTrue\tTrue");
	/* and each frame's input what the script held for it */
	int64_t wrong = 0;
	for (int64_t f = from; f < to; f++)
	{
		const auto input = session.run("movieInput", {f}, error);
		std::string text;
		if (input) fromValue(*input, text);
		const bool pressed = text.find("P1 A\n") != std::string::npos;
		wrong += pressed != (f % 3 == 0);
	}
	CHECK(wrong == 0);
	/* turbo held: the scripts are left out, unless Customize says to run them then */
	auto seen = [&] {
		lines.clear();
		lua.run("print(#seen)", "n", error);
		return lines.empty() ? int64_t{-1} : static_cast<int64_t>(std::stoll(lines.back()));
	};
	auto run = [&](int64_t frames) {
		const int64_t until = session.frame.get() + frames;
		session.run("play", {}, error);
		const bool ran = d.until([&] { return session.frame.get() >= until; }, 60);
		session.run("pause", {}, error);
		return ran && d.until([&] { return !session.running.get(); }, 5);
	};
	const int64_t had = seen();
	session.scriptsDuringTurbo(false);
	session.holdTurbo(true);
	CHECK(run(100));
	CHECK(seen() == had);
	session.scriptsDuringTurbo(true);
	const int64_t at = session.frame.get();
	CHECK(run(100));
	CHECK(seen() == had + session.frame.get() - at);
	session.holdTurbo(false);
	session.setScriptTurns({}, {});
	return true;
}

bool freezes(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-freezes-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	fs::copy_file(rom, dir / "other.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	/* edits before the current frame run the machine back to where it was */
	session.autoRestore.set(true);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	RamWatchViewModel watches(d, session);
	RamSearchViewModel search(d, session);
	HexEditorViewModel hex(d, session);
	std::string error;
	auto advance = [&](int n) {
		const int64_t to = session.frame.get() + n;
		for (int i = 0; i < n; i++) session.run("frameAdvance", {}, error);
		return d.until([&] { return session.frame.get() == to; }, 20);
	};
	auto settle = [&] { d.until([] { return false; }, 0.2); };
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	/* TAStudio's recording mode: what is held becomes the frame */
	session.recordingMode.set(true);
	/* a byte the game never writes */
	const int64_t at = 4000;
	session.key("Down", true);
	CHECK(advance(10));
	const uint8_t untouched = session.readDomain("RAM").at(at);
	CHECK(untouched != 0x5A);
	CHECK(session.run("freeze", {std::string("RAM"), at, int64_t{1}, false, int64_t{0x5A}}, error).has_value());
	CHECK(session.frozenCount.get() == 1 && session.frozen("RAM", at) && !session.frozen("RAM", at + 1));
	CHECK(advance(3));
	CHECK(session.readDomain("RAM").at(at) == 0x5A);
	/* a replay inside the engine writes it too: an edit before the frame the machine is on */
	CHECK(session.run("writeMemory", {std::string("RAM"), at, std::string(1, static_cast<char>(untouched))}, error).has_value());
	CHECK(session.readDomain("RAM").at(at) == untouched);
	roll.run("toggle", {int64_t{2}, int64_t{4}}, error);
	settle();
	CHECK(d.until([&] { return session.frame.get() == 13; }, 20));
	CHECK(session.readDomain("RAM").at(at) == 0x5A);
	/* refused where the machine cannot write */
	CHECK(!session.run("freeze", {std::string("NoSuchDomain"), at, int64_t{1}, false, int64_t{1}}, error).has_value());
	CHECK(error == "no memory domain NoSuchDomain");
	CHECK(session.freezes().size() == 1);
	/* the tool windows bind to whether anything is frozen (Unfreeze All shown) by name */
	CHECK(d.until([&] { return watches.get("anyFrozen") == Value(true) && search.get("anyFrozen") == Value(true) &&
		hex.get("anyFrozen") == Value(true); }, 5));
	CHECK(watches.get("selectionFrozen").has_value() && search.get("selectionFrozen").has_value() && hex.get("pickedFrozen").has_value());
	/* the same game run again keeps it: written from its first frame */
	session.run("restart", {}, error);
	CHECK(d.until([&] { return session.opens.get() == 2 && session.frame.get() == 0; }, 60));
	settle();
	CHECK(session.frozenCount.get() == 1);
	CHECK(advance(1));
	CHECK(session.readDomain("RAM").at(at) == 0x5A);
	/* Toggle All Freezes: off and said so, the game's own byte back on a fresh start */
	session.run("toggleAllFreezes", {}, error);
	CHECK(session.frozenCount.get() == 0 && session.freezes().size() == 1 && session.status.get() == "Freezes toggled (off)");
	session.run("restart", {}, error);
	CHECK(d.until([&] { return session.opens.get() == 3 && session.frame.get() == 0; }, 60));
	CHECK(advance(1));
	CHECK(session.readDomain("RAM").at(at) == untouched);
	session.run("toggleAllFreezes", {}, error);
	CHECK(session.frozenCount.get() == 1 && session.status.get() == "Freezes toggled (on)");
	/* the machine stops: the freeze is switched off, not removed */
	session.key("Down", false);
	session.recordingMode.set(true);
	session.run("scriptHold", {std::string("P1 Up\nP1 Down\nP1 Left\nP1 Right\nP1 A\nP1 B\nP1 Start\nP1 Select")}, error);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.status.get().find("The machine stopped") == 0; }, 20));
	settle();
	CHECK(session.frozenCount.get() == 0 && session.freezes().size() == 1 && !session.freezes().front().enabled);
	/* and asked what now, as Chimera's The core stopped: the frame, why, the
	 * latest safe point, frame 0, the freeze switched off (review, 2026-10-26) */
	{
		CHECK(d.until([&] { return session.stoppedAt.get() >= 0; }, 5));
		const int64_t at = session.stoppedAt.get(), safe = session.stoppedSafePoint.get();
		CHECK(at == session.frame.get() && !session.stoppedReason.get().empty() && safe >= 0 && safe <= at &&
			session.stoppedCanRestart.get() && session.stoppedFreezesOff.get() == 1);
		/* back to the safe point: the question gone, the machine there and running again */
		CHECK(session.run("stoppedChoice", {std::string("back")}, error).has_value() && session.stoppedAt.get() == -1);
		CHECK(d.until([&] { return session.frame.get() == safe; }, 20));
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == safe + 1; }, 20) && session.stoppedAt.get() == -1);
		CHECK(!session.run("stoppedChoice", {std::string("sideways")}, error) && error == "no choice sideways");
	}
	/* another game: gone */
	session.run("toggleAllFreezes", {}, error);
	CHECK(session.frozenCount.get() == 1);
	openGame(session, package, (dir / "other.testrom").string(), error);
	CHECK(d.until([&] { return session.opens.get() == 4 && session.isOpen.get(); }, 60));
	CHECK(d.until([&] { return session.freezes().empty() && session.frozenCount.get() == 0; }, 20));
	/* and closing the game lets them go */
	CHECK(session.run("freeze", {std::string("RAM"), at, int64_t{1}, false, int64_t{0x11}}, error).has_value());
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	CHECK(session.freezes().empty() && session.frozenCount.get() == 0);
	removeTree(dir);
	return true;
}

/* New Project, as Chimera's window makes one: a core, its machine, files
 * in the slots it declares, its settings, its firmware; made, then opened */
std::string lower(std::string s)
{
	for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

/* Chimera's compile step (its wizard's last page), for a core that compiles
 * a game's code before a project is made, as RPCS3's: the synthetic core's
 * compile session (six modules, a share a session) run by the headless
 * runner, side by side; the modules the game's manifest lists, Create
 * refused until they are all there, a module gone said */
/* The MCP server's Lua tools (issue 355), as Chimera's: run_lua's code runs to
 * its end, what it returned given back as JSON and what it printed with it,
 * waiting for a frame refused; lua_script starts a file as Open Script does,
 * and stops it out of the list. And the turns scripts are given as Chimera's:
 * emu.yield goes on at the window's turn with no frame run, emu.frameadvance
 * only after a frame; a machine opened or closed starts the running scripts
 * again from their beginning. */
/* Issue 775: a Lua script's speed (client.speedmode) is in effect while
 * the script that set it runs, and the person's own speed is back when it
 * stops; the settings keep only the person's own, under the name it always
 * had. Before, main.cpp kept speedPercent itself, so a script's 400% was
 * written to the settings and the next session played at 400% with no
 * script running. The store is kept here as main.cpp keeps it. */
void scriptSpeed()
{
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-script-speed-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	const std::string file = (dir / "settings.json").string();
	std::ofstream(file) << "{\n\t\"session.speedPercent\": 150\n}\n";
	auto keptSpeed = [&file]() -> int64_t {
		std::ifstream in(file);
		std::stringstream ss;
		ss << in.rdbuf();
		json::Json all;
		std::string error;
		if (!json::parse(ss.str(), all, error)) return -1;
		const json::Json *v = all.find("session.speedPercent");
		return v != nullptr && v->kind == json::Json::Kind::Number ? static_cast<int64_t>(v->number()) : -1;
	};
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	{
		ConfigStore store(file);
		/* as main.cpp keeps it */
		store.keep(session, "ownSpeedPercent", "session.speedPercent");
		LuaBridge lua;
		lua.add(session);
		LuaConsoleViewModel console(d, lua);
		lua.add(console);
		std::string error;
		auto run = [&](const char *name, Args args = {}) { return console.run(name, args, error); };
		/* the person's speed, read from the settings, is in effect */
		CHECK(session.speedPercent.get() == 150 && session.ownSpeedPercent.get() == 150);
		/* a script that runs on sets 400%: in effect, and the settings keep 150 */
		run("openScript", {scriptFile("client.speedmode(400)\nwhile true do emu.frameadvance() end", "fast")});
		CHECK(lua.running());
		CHECK(session.speedPercent.get() == 400 && session.ownSpeedPercent.get() == 150);
		CHECK(keptSpeed() == 150);
		std::printf("script speed: while the script runs %lld%%, kept %lld%%\n", static_cast<long long>(session.speedPercent.get()),
			static_cast<long long>(keptSpeed()));
		/* it stops: the person's own speed is back */
		run("stopAll");
		CHECK(!lua.running());
		CHECK(session.speedPercent.get() == 150 && keptSpeed() == 150);
		std::printf("script speed: after it stopped %lld%%, kept %lld%%\n", static_cast<long long>(session.speedPercent.get()),
			static_cast<long long>(keptSpeed()));
		/* a speed the person picks while a script's is in effect is theirs: kept, and it stays when the script stops */
		run("openScript", {scriptFile("client.speedmode(300)\nwhile true do emu.frameadvance() end", "faster")});
		CHECK(session.speedPercent.get() == 300 && keptSpeed() == 150);
		std::string err;
		session.run("speedDown", {}, err);
		CHECK(session.speedPercent.get() == 200 && session.ownSpeedPercent.get() == 200 && keptSpeed() == 200);
		run("stopAll");
		CHECK(session.speedPercent.get() == 200 && keptSpeed() == 200);
		/* another script stopping leaves a script's speed in effect: only the one that set it ends it */
		run("openScript", {scriptFile("client.speedmode(50)\nwhile true do emu.frameadvance() end", "slow")});
		run("openScript", {scriptFile("event.onframeend(function() end)", "other")});
		CHECK(session.speedPercent.get() == 50 && lua.seen().states.size() == 2);
		int64_t other = 0;
		for (const auto &[id, state] : lua.seen().states) other = std::max(other, id);
		lua.stop(other);
		CHECK(session.speedPercent.get() == 50 && keptSpeed() == 200);
		/* the settings read again (Load Config From) while a script's speed is in effect: in effect once it stops */
		session.ownSpeedPercent.set(75);
		CHECK(session.speedPercent.get() == 50 && keptSpeed() == 75);
		run("stopAll");
		CHECK(session.speedPercent.get() == 75 && keptSpeed() == 75);
		/* a script whose code ends with nothing registered stops at once, and its speed with it */
		run("openScript", {scriptFile("client.speedmode(800)", "once")});
		CHECK(!lua.running() && session.speedPercent.get() == 75 && keptSpeed() == 75);
		/* the console's line is no script that stops: its speed stays until the person picks one, and is not kept */
		run("execute", {std::string("client.speedmode(25)")});
		CHECK(session.speedPercent.get() == 25 && keptSpeed() == 75);
		session.speedPercent.set(100);
		CHECK(session.ownSpeedPercent.get() == 100 && keptSpeed() == 100);
	}
	/* the next start reads the person's speed, never a script's */
	{
		ConfigStore store(file);
		SessionViewModel next(d, inputs);
		store.keep(next, "ownSpeedPercent", "session.speedPercent");
		CHECK(next.speedPercent.get() == 100);
	}
	std::error_code ec;
	fs::remove_all(dir, ec);
}

/* Issue 773: the machine's thread asks the system for the processor's
 * performance cores as it starts, and again, on that thread, whenever the
 * setting changes; the setting is kept as the window keeps it. The call
 * itself (the engine's) is tested by engine_performance_cores. */
namespace {
std::mutex coresLock;
std::vector<std::pair<std::thread::id, int32_t>> coresAsked;
int32_t recordCores(int32_t on)
{
	std::lock_guard<std::mutex> lock(coresLock);
	coresAsked.emplace_back(std::this_thread::get_id(), on);
	return 0;
}
std::vector<std::pair<std::thread::id, int32_t>> askedNow()
{
	std::lock_guard<std::mutex> lock(coresLock);
	return coresAsked;
}
} // namespace

void performanceCores()
{
	namespace fs = std::filesystem;
	auto *before = SessionViewModel::performanceCoresCall;
	SessionViewModel::performanceCoresCall = &recordCores;
	ManualDispatcher d;
	InputLog inputs;
	{
		SessionViewModel session(d, inputs);
		std::thread::id machine;
		session.onMachineThreadWait([&machine] { machine = std::this_thread::get_id(); });
		/* on at first, and asked for as the machine's thread starts, on that thread */
		auto asked = askedNow();
		CHECK(session.performanceCores.get());
		CHECK(asked.size() == 1 && machine != std::this_thread::get_id());
		CHECK(!asked.empty() && asked[0].first == machine && asked[0].second == 1);
		/* turned off: left to the system, on the machine's thread */
		session.performanceCores.set(false);
		session.onMachineThreadWait([] {});
		asked = askedNow();
		CHECK(asked.size() == 2 && asked.back().first == machine && asked.back().second == 0);
		session.performanceCores.set(true);
		session.onMachineThreadWait([] {});
		asked = askedNow();
		CHECK(asked.size() == 3 && asked.back().first == machine && asked.back().second == 1);
		/* kept in the settings as main.cpp keeps it: off in the file, off when read */
		const fs::path dir = fs::temp_directory_path() / ("chimera-test-cores-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
		fs::create_directories(dir);
		std::ofstream((dir / "settings.json").string()) << "{\n\t\"session.performanceCores\": false\n}\n";
		{
			ConfigStore store((dir / "settings.json").string());
			store.keep(session, "performanceCores");
			session.onMachineThreadWait([] {});
			asked = askedNow();
			CHECK(!session.performanceCores.get() && asked.size() == 4 && asked.back().first == machine && asked.back().second == 0);
		}
		std::error_code ec;
		fs::remove_all(dir, ec);
		std::printf("performance cores: asked %zu times on the machine's thread: %d %d %d %d\n", asked.size(),
			asked.size() > 0 ? asked[0].second : -1, asked.size() > 1 ? asked[1].second : -1, asked.size() > 2 ? asked[2].second : -1,
			asked.size() > 3 ? asked[3].second : -1);
	}
	SessionViewModel::performanceCoresCall = before;
}

void luaForAgent()
{
	ManualDispatcher d;
	Sample vm(d);
	LuaBridge lua;
	lua.add(vm);
	LuaConsoleViewModel console(d, lua);
	lua.add(console);
	console.luaFolder.set(scriptFolder().string());
	std::string results, error;
	/* an expression gives its values, as on the console's line, and the code is shown */
	CHECK(console.runForAgent("1 + 1, 'x'", results, error) && results == "[2, \"x\"]");
	CHECK(console.takeOutputForAgent() == "[agent] 1 + 1, 'x'\n" && console.takeOutputForAgent().empty());
	/* statements give what they return; a table with keys 1 to n is a list, what it printed comes with it */
	CHECK(console.runForAgent("print('hello from the agent') return {1, 2, x = nil}, 1 + 1", results, error) && results == "[[1, 2], 2]");
	CHECK(console.takeOutputForAgent() == "[agent] print('hello from the agent') return {1, 2, x = nil}, 1 + 1\nhello from the agent\n");
	/* else an object by its keys' names; a whole number said as one, a function as such */
	CHECK(console.runForAgent("return {b = 2.0, a = {[3] = true, z = 2.5}}, print, nil", results, error) &&
		results == "[{\"a\": {\"3\": true, \"z\": 2.5}, \"b\": 2}, \"(a function)\", null]");
	/* tables within tables followed eight deep */
	CHECK(console.runForAgent("local t = {} local c = t for i = 1, 10 do c.n = {} c = c.n end return t", results, error) &&
		results == "[{\"n\": {\"n\": {\"n\": {\"n\": {\"n\": {\"n\": {\"n\": {\"n\": \"(a table, too deep to show)\"}}}}}}}}]");
	/* an error is the agent's, and shown */
	console.takeOutputForAgent();
	CHECK(!console.runForAgent("emu.nope()", results, error) && error.find("nope") != std::string::npos);
	CHECK(console.takeOutputForAgent() == "[agent] emu.nope()\n" + error + "\n");
	CHECK(!console.runForAgent("syntax error here", results, error) && error.find("input:1:") != std::string::npos);
	/* waiting for a frame is refused, as Chimera's refuses it, and nothing is left waiting */
	CHECK(!console.runForAgent("emu.frameadvance()", results, error) && error.find("emu.frameadvance() is not allowed during any callbacks") != std::string::npos);
	CHECK(!console.runForAgent("emu.yield()", results, error) && error.find("emu.yield() is not allowed") != std::string::npos);
	CHECK(!console.runForAgent("coroutine.yield()", results, error) && error.find("lua_script") != std::string::npos && !lua.running());
	/* code that never ends is stopped after its seconds, and the console goes on (issue 571: it held the window) */
	{
		const auto start = std::chrono::steady_clock::now();
		CHECK(!console.runForAgent("local n = 0 while true do n = n + 1 end", results, error, 1) &&
			error.find("run_lua stopped the code after 1 seconds, as it had not ended") != std::string::npos);
		const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		std::printf("run_lua: a loop that never ends stopped after %.2f s: %s\n", took, error.c_str());
		CHECK(took >= 0.9 && took < 3);
		CHECK(console.runForAgent("return 40 + 2", results, error) && results == "[42]");
	}
	/* a function it registers keeps it, and runs on each frame */
	CHECK(console.runForAgent("agentSeen = 0 event.onframeend(function() agentSeen = agentSeen + 1 end)", results, error) && results == "[]");
	CHECK(lua.running());
	console.frameDone();
	CHECK(console.runForAgent("agentSeen", results, error) && results == "[1]");
	/* lua_script: a file started as Open Script starts it, in the list; stopped, taken out */
	const std::string waits = scriptFile("frames = 0\nprint('the script started')\n"
		"event.onframeend(function() end)\n"
		"while true do frames = frames + 1 emu.frameadvance() end", "agent-frames");
	const std::string yields = scriptFile("yielded = 0\nwhile true do yielded = yielded + 1 emu.yield() end", "agent-yields");
	console.takeOutputForAgent();
	CHECK(console.scriptForAgent(waits, false) && console.takeOutputForAgent() == "the script started\n");
	CHECK(console.scriptForAgent(yields, false));
	RowModel &list = *console.rowLists()[1].model;
	CHECK(list.rowCount() == 2);
	/* the window's turn with no frame: the one in emu.yield goes on, the one waiting for a frame does not */
	CHECK(console.runForAgent("frames, yielded", results, error) && results == "[1, 1]");
	lua.yieldTurn();
	lua.yieldTurn();
	CHECK(console.runForAgent("frames, yielded", results, error) && results == "[1, 3]");
	/* a frame: both */
	console.frameDone();
	CHECK(console.runForAgent("frames, yielded, agentSeen", results, error) && results == "[2, 4, 2]");
	/* a machine opened or closed: every script stopped, those that ran started again; the agent's code goes */
	console.restartScripts();
	CHECK(console.runForAgent("frames, yielded, agentSeen", results, error) && results == "[1, 1, 2]");
	console.frameDone();
	CHECK(console.runForAgent("frames, agentSeen", results, error) && results == "[2, 2]");
	CHECK(list.rowCount() == 2 && console.scriptForAgent(waits, false));
	CHECK(!console.scriptForAgent(waits, true) && list.rowCount() == 1);
	CHECK(!console.scriptForAgent(scriptFile("print('done at once')", "agent-once"), false) && list.rowCount() == 2);
	CHECK(console.takeOutputForAgent().find("done at once") != std::string::npos);
	console.scriptForAgent(yields, true);
	console.scriptForAgent((scriptFolder() / "agent-once.lua").string(), true);
	CHECK(list.rowCount() == 0 && !lua.running());
}

/* The MCP server's create_project (issue 355): the agent's answers taken
 * through the New Project form as Chimera's wizard takes them, the project
 * made and opened; what keeps it from being made said in Chimera's words,
 * firmware not found listed with the files that would do */
bool createForAgent(const char *package, const char *rom, const char *hashedPackage)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(hashedPackage, ec) == 0 || ec)
	{
		std::printf("SKIP create_project: no package with a hashed firmware was made\n");
		return false;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-agent-project-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "Cores");
	fs::create_directories(dir / "Firmware");
	fs::create_directories(dir / "Elsewhere");
	fs::copy_file(package, dir / "Cores" / "synth-box.chimeraCore");
	fs::copy_file(hashedPackage, dir / "Cores" / "synth-hashed.chimeraCore");
	const std::string game = (dir / "walker.testrom").string();
	fs::copy_file(rom, game);
	/* the file the hashed package's firmware pins, under another name */
	std::ofstream(dir / "Elsewhere" / "the-logo.bin", std::ios::binary) << "the original logo";
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (dir / "Cores").string(), error);
	installed.set("firmwareFolder", (dir / "Firmware").string(), error);
	session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
		[&installed] { return installed.firmwareFolders(); });
	NewProjectViewModel agent(d, session, installed);
	auto ask = [&](NewProjectViewModel::AgentRequest request) {
		std::optional<NewProjectViewModel::AgentOutcome> got;
		agent.completeForAgent(request, [&](NewProjectViewModel::AgentOutcome o) { got = std::move(o); });
		d.until([&] { return got.has_value(); }, 20);
		return got.value_or(NewProjectViewModel::AgentOutcome{false, "no answer", {}, {}});
	};
	NewProjectViewModel::AgentRequest r;
	r.core = "No Such Core";
	r.games = {game};
	CHECK(ask(r).refusal == "There is no core called 'No Such Core' in the cores folder. list_cores names them.");
	r.core = "Synth";
	r.system = "Nope";
	const auto notThat = ask(r);
	CHECK(!notThat.made && notThat.refusal.rfind("Synth is a ", 0) == 0 && notThat.refusal.find(", not a 'Nope'.") != std::string::npos);
	r.system.clear();
	r.games = {(dir / "nothing.testrom").string()};
	CHECK(ask(r).refusal == "There is no file at '" + (dir / "nothing.testrom").string() + "'.");
	r.games.clear();
	r.files = {{"nope", game}};
	CHECK(ask(r).refusal.rfind("Synth has no slot 'nope'. Its slots: ", 0) == 0);
	r.files.clear();
	r.games = {game};
	json::parse("{\"NoSuchSetting\": 1}", r.settings, error);
	CHECK(ask(r).refusal == "Synth has no setting called 'NoSuchSetting'. describe_core lists its settings.");
	r.settings = json::Json();
	/* a file the slot does not take: refused, and said so, not called made (issues 422, 664) */
	std::ofstream(dir / "notes.txt") << "not a game";
	r.games.clear();
	r.files = {{"rom", (dir / "notes.txt").string()}};
	const auto wrongKind = ask(r);
	CHECK(!wrongKind.made && wrongKind.refusal == "notes.txt is not a kind of file this core takes. Game takes .testrom files.");
	r.files.clear();
	r.games = {game};
	/* by its package's file name; the firmware it pins found nowhere: listed, with where it was looked for */
	r.core = "synth-hashed.chimeraCore";
	const auto missing = ask(r);
	CHECK(!missing.made && missing.refusal == "Firmware the project needs was not found: The logo.");
	CHECK(json::write(missing.missing) ==
		"[{\"id\": \"logo\", \"name\": \"The logo\", \"accepted\": [{\"file\": \"logo.bin\", \"size\": null, \"sha1\": \"CE31CFD83A86A850B5B110A3AC05B634F186C1F1\"}]}]");
	CHECK(json::write(missing.searched).find(json::quote((dir / "Firmware").string())) != std::string::npos);
	/* found in the folder the agent names: made and opened */
	r.firmwareFolder = (dir / "Elsewhere").string();
	const auto made = ask(r);
	CHECK(made.made && made.refusal.empty());
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get() && session.coreName.get() == "Synth Hashed"; }, 30));
	/* another, over it */
	r = {};
	r.core = "synth";
	r.games = {game};
	CHECK(ask(r).made);
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get() && session.coreName.get() == "Synth"; }, 30));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	fs::remove_all(dir, ec);
	return true;
}

/* A file of the given size holding nothing, made at once: sparse where the
 * system can, so it takes no room on the disk (defined at the end of this
 * file, beside the only system header it needs) */
bool makeLargeFile(const std::string &path, uint64_t size);

/* A large file is read away from the window (issue 611): the window's thread
 * is back at once, the bytes read so far are told, a stop is honoured, and a
 * file that was read to its end is the game's. */
bool largeFileStep(const char *compilePackage, const char *hashedPackage)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(compilePackage, ec) == 0 || ec)
	{
		std::printf("SKIP the large file step: no compiling package\n");
		return true;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-large-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "Cores");
	fs::copy_file(compilePackage, dir / "Cores" / "synth-compile.chimeraCore");
	if (hashedPackage != nullptr) fs::copy_file(hashedPackage, dir / "Cores" / "synth-hashed.chimeraCore");
	/* 48 MB of something: more than the size read at once, and a few reports long */
	const std::string big = (dir / "big.testrom").string();
	{
		std::ofstream out(big, std::ios::binary);
		const std::string block(1 << 20, 'q');
		for (int i = 0; i < 48; i++) out << block;
	}
	/* as a file a person picks is: not written a moment ago. A file written
	 * less than two seconds before it is read is not remembered and is read
	 * again when asked again (2568b620), which here would start the count
	 * over while the step watches it go up (failed on macOS CI) */
	std::this_thread::sleep_for(std::chrono::milliseconds(2100));
	/* 40 GB of nothing, a sparse file: long enough to be stopped half way */
	const std::string huge = (dir / "huge.testrom").string();
	CHECK(makeLargeFile(huge, 40ull << 30) && fs::file_size(huge, ec) == 40ull << 30);
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (dir / "Cores").string(), error);
	auto owned = std::make_unique<NewProjectViewModel>(d, session, installed);
	NewProjectViewModel &wizard = *owned;
	wizard.compileRoot.set((dir / "compiled").string());
	CHECK(wizard.run("chooseCore", {std::string("Synth Compile")}, error).has_value());
	int64_t most = 0;
	int64_t lastDone = 0;
	bool steady = true;
	/* the call returns with the file still being read, and the view told so */
	CHECK(wizard.run("addFile", {std::string("rom"), big}, error).has_value());
	CHECK(wizard.hashing.get() && wizard.hashFile.get() == "big.testrom" && wizard.hashTotal.get() == 48ll << 20);
	CHECK(wizard.hashStatus.get() == "Reading big.testrom...");
	CHECK(!wizard.compileReady.get() && wizard.compileStatus.get() == "Reading big.testrom...");
	CHECK(d.until([&] {
		/* the count only goes up while the reading goes on (it is put back to 0 when it ends) */
		if (wizard.hashing.get())
		{
			steady = steady && wizard.hashDone.get() >= lastDone;
			lastDone = wizard.hashDone.get();
			most = std::max(most, lastDone);
		}
		return !wizard.hashing.get();
	}, 60));
	/* done: its hash is known, and what the game's code is is looked at now */
	char sha[41] = {};
	CHECK(ce_sha1_file_known(big.c_str(), sha, nullptr) == 1);
	CHECK(wizard.hashFile.get().empty() && wizard.hashDone.get() == 0 && wizard.hashStatus.get().empty());
	CHECK(steady && wizard.compileAsked.get());
	CHECK(wizard.compileStatus.get() == "This game's code is not compiled yet: Compile does it.");
	std::printf("large file: read in the background, %lld of %lld bytes seen last\n", static_cast<long long>(most), 48ll << 20);

	/* another, stopped half way: it stays in its slot, marked not read, and nothing is kept of it */
	CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), huge}, error).has_value());
	CHECK(wizard.hashing.get());
	CHECK(d.until([&] { return wizard.hashDone.get() > 0 && wizard.hashStatus.get().rfind("Reading huge.testrom: ", 0) == 0; }, 60));
	const int64_t seen = wizard.hashDone.get();
	CHECK(seen > 0 && seen < 40ll << 30 && wizard.hashTotal.get() == 40ll << 30);
	CHECK(wizard.run("cancelHash", {}, error).has_value());
	CHECK(!wizard.hashing.get() && wizard.hashFile.get().empty());
	const std::string stopped = "Stopped reading huge.testrom. It stays picked, marked not read; Create or Compile reads it again.";
	CHECK(wizard.status.get() == stopped);
	CHECK(!wizard.statusIsError.get()); /* progress and information are not errors (issue 620) */
	RowModel *slots = nullptr;
	for (const auto &r : wizard.rowLists())
		if (r.name == "slots") slots = r.model;
	CHECK(slots != nullptr && std::get<int64_t>(slots->cell(0, 8)) == 1 && std::get<std::string>(slots->cell(0, 7)) == "huge.testrom (not read)");
	CHECK(!wizard.compileReady.get() && wizard.compileStatus.get() == stopped);
	/* the reading ends soon after, and says nothing more */
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	d.pump();
	CHECK(!wizard.hashing.get() && ce_sha1_file_known(huge.c_str(), sha, nullptr) == 0);
	CHECK(wizard.status.get() == stopped);
	/* Compile reads a file stopped again, with the same bar, and goes on when
	 * it is known (256 MB of nothing: over the size read at once, and quick to
	 * read to its end on every system CI has) */
	const std::string two1 = (dir / "two1.testrom").string(), two2 = (dir / "two2.testrom").string();
	for (const std::string &f : {two1, two2})
	{
		CHECK(makeLargeFile(f, 256ull << 20));
	}
	CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), two1}, error).has_value() && wizard.hashing.get());
	CHECK(wizard.run("cancelHash", {}, error).has_value() && !wizard.hashing.get());
	CHECK(std::get<std::string>(slots->cell(0, 7)) == "two1.testrom (not read)");
	CHECK(wizard.run("compile", {}, error).has_value() && error.empty() && wizard.hashing.get() && wizard.hashFile.get() == "two1.testrom");
	CHECK(std::get<std::string>(slots->cell(0, 7)) == "two1.testrom");
	CHECK(d.until([&] { return !wizard.hashing.get(); }, 120));
	/* known now, and Compile went on (no runner here, so it said so) */
	CHECK(ce_sha1_file_known(two1.c_str(), sha, nullptr) == 1 && wizard.status.get() != stopped);
	/* and Create does the same */
	CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), two2}, error).has_value() && wizard.hashing.get());
	CHECK(wizard.run("cancelHash", {}, error).has_value() && std::get<std::string>(slots->cell(0, 7)) == "two2.testrom (not read)");
	const fs::path made = dir / "made.chimeraProject";
	CHECK(wizard.run("create", {made.string()}, error).has_value() && error.empty() && wizard.hashing.get() && wizard.hashFile.get() == "two2.testrom");
	CHECK(d.until([&] { return !wizard.hashing.get(); }, 120));
	CHECK(ce_sha1_file_known(two2.c_str(), sha, nullptr) == 1 && wizard.status.get() == "Compile this game's code first.");
	std::printf("large file: stopped at %lld of %lld bytes, kept and marked not read, read again by Compile and by Create\n",
		static_cast<long long>(seen), 40ll << 30);

	/* a firmware folder scanned: a large file in it is read away from the window, with the same bar */
	if (hashedPackage != nullptr)
	{
		CHECK(wizard.run("chooseCore", {std::string("Synth Hashed")}, error).has_value());
		installed.set("firmwareFolder", (dir / "nowhere").string(), error);
		fs::create_directories(dir / "scanA");
		CHECK(makeLargeFile((dir / "scanA" / "huge.bin").string(), 2000000000ull)); /* a firmware file is under 2 GB */
		CHECK(wizard.run("scanFolder", {(dir / "scanA").string(), false}, error).has_value());
		CHECK(wizard.hashing.get() && wizard.hashFile.get() == "huge.bin");
		CHECK(d.until([&] { return wizard.hashDone.get() > 0; }, 60));
		CHECK(wizard.run("cancelHash", {}, error).has_value() && !wizard.hashing.get());
		CHECK(wizard.status.get() == "Stopped reading huge.bin. scanned 1 file; nothing new matched");
		/* a folder with a large file and the real one: both read, the scan completes */
		fs::create_directories(dir / "scanB");
		CHECK(makeLargeFile((dir / "scanB" / "two.bin").string(), 64ull << 20));
		std::ofstream(dir / "scanB" / "logo.bin", std::ios::binary) << "the original logo";
		CHECK(wizard.run("scanFolder", {(dir / "scanB").string(), false}, error).has_value());
		CHECK(d.until([&] { return !wizard.hashing.get() && wizard.status.get().rfind("scanned", 0) == 0; }, 120));
		CHECK_TEXT(wizard.status.get(), "scanned 2 files; 1 requirement resolved");
		CHECK(wizard.firmwareMissing.get().empty());
		std::printf("large file: a folder scan reads a large file in the background and can be stopped\n");
	}
	/* the reading itself has stopped, not only been forgotten: the view model
	 * waits for it to end when it goes, and 40 GB would take longer than this */
	const auto before = std::chrono::steady_clock::now();
	owned.reset();
	const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
	CHECK(waited < 5.0);
	std::printf("large file: stopped at %lld of %lld bytes, the reading ended within %.2f s\n", static_cast<long long>(seen), 40ll << 30, waited);
	fs::remove_all(dir, ec);
	return true;
}

bool compileStep(const char *compilePackage, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	const char *runner = std::getenv("CHIMERA_RUN");
	if (runner == nullptr || !fs::exists(runner, ec) || fs::file_size(compilePackage, ec) == 0)
	{
		std::printf("SKIP the compile step: no runner (CHIMERA_RUN) or no compiling package\n");
		return true;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-compile-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "Cores");
	fs::copy_file(compilePackage, dir / "Cores" / "synth-compile.chimeraCore");
	const std::string game = (dir / "walker.testrom").string();
	fs::copy_file(rom, game);
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (dir / "Cores").string(), error);
	session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
		[&installed] { return installed.firmwareFolders(); });
	NewProjectViewModel wizard(d, session, installed);
	wizard.compileRunner.set(runner);
	wizard.compileRoot.set((dir / "compiled").string());
	CHECK(wizard.run("chooseCore", {std::string("Synth Compile")}, error).has_value());
	CHECK(!wizard.compileAsked.get());
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value());
	CHECK(wizard.compileAsked.get() && !wizard.compileReady.get() &&
		wizard.compileStatus.get() == "This game's code is not compiled yet: Compile does it.");
	const fs::path made = dir / "compiled.chimeraProject";
	CHECK(!wizard.run("create", {made.string()}, error) && error == "Compile this game's code first.");
	/* compiled: every session's share, the game's manifest */
	CHECK(wizard.run("compile", {}, error).has_value() && wizard.compiling.get());
	CHECK(d.until([&] { return !wizard.compiling.get(); }, 60));
	RowModel *modules = nullptr;
	for (const auto &r : wizard.rowLists())
		if (r.name == "compiled") modules = r.model;
	CHECK(modules != nullptr && modules->rowCount() == 6);
	CHECK(wizard.compileReady.get() && wizard.compileStatus.get() == "All 6 modules are compiled." && wizard.compileDone.get() == 6 &&
		wizard.compileTotal.get() == 6);
	char sha[41] = {};
	ce_sha1_file(game.c_str(), sha, nullptr);
	const fs::path folder = dir / "compiled" / sha;
	const std::string manifest = readFile(folder / "manifest.json");
	CHECK(manifest.find("\"rom\": \"walker.testrom\"") != std::string::npos && manifest.find("synth/module5.bin") != std::string::npos &&
		manifest.find("\"core\": \"Synth Compile\"") != std::string::npos);
	/* a module gone: said, and Create waits again */
	fs::remove(folder / "synth" / "module3.bin");
	CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value());
	CHECK(!wizard.compileReady.get() && wizard.compileStatus.get() == "5 of 6 modules are there: Compile does the rest.");
	CHECK(wizard.run("compile", {}, error).has_value());
	CHECK(d.until([&] { return !wizard.compiling.get(); }, 60) && wizard.compileReady.get());
	CHECK(wizard.run("create", {made.string()}, error).has_value());
	CHECK(d.until([&] { return session.isOpen.get() && session.projectPath.get() == made.string(); }, 60));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* code another build of the core compiled is not this build's (issues
	 * 361 and 383): New Project compiles it again, from nothing, and a
	 * session removes it before the core can read it */
	{
		const std::string thisBuild = readFile(folder / "manifest.json");
		auto olderBuild = [&] {
			std::string m = thisBuild;
			const std::string key = "\"coreVersion\": \"";
			const size_t at = m.find(key) + key.size();
			m.replace(at, m.find('"', at) - at, "older");
			std::ofstream(folder / "manifest.json", std::ios::binary) << m;
			std::ofstream(folder / "synth" / "stale.bin") << "an older build's code";
		};
		olderBuild();
		CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
		CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value());
		CHECK(!wizard.compileReady.get() && wizard.compileStatus.get() ==
			"This game's code was compiled by Synth Compile older, not by this build of the core: Compile does it again.");
		CHECK(wizard.run("compile", {}, error).has_value());
		CHECK(d.until([&] { return !wizard.compiling.get(); }, 60) && wizard.compileReady.get());
		CHECK(!fs::exists(folder / "synth" / "stale.bin") && readFile(folder / "manifest.json").find("\"coreVersion\": \"older\"") == std::string::npos);
		/* a session: the older build's code goes when the project opens */
		olderBuild();
		session.compileCacheRoot.set((dir / "compiled").string());
		session.run("openProject", {made.string(), (dir / "Cores" / "synth-compile.chimeraCore").string()}, error);
		CHECK(d.until([&] { return session.isOpen.get(); }, 60));
		CHECK(!fs::exists(folder / "synth" / "stale.bin") && !fs::exists(folder / "synth" / "module3.bin"));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		/* files no manifest names a build for go too; this build's stay */
		fs::remove(folder / "manifest.json");
		std::ofstream(folder / "unnamed.bin") << "whose?";
		session.run("openProject", {made.string(), (dir / "Cores" / "synth-compile.chimeraCore").string()}, error);
		CHECK(d.until([&] { return session.isOpen.get(); }, 60));
		CHECK(!fs::exists(folder / "unnamed.bin") && fs::exists(folder / "manifest.json"));
		std::ofstream(folder / "kept.bin") << "this build's";
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		session.run("openProject", {made.string(), (dir / "Cores" / "synth-compile.chimeraCore").string()}, error);
		CHECK(d.until([&] { return session.isOpen.get(); }, 60) && fs::exists(folder / "kept.bin"));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
#ifndef _WIN32
	/* Sessions killed for want of memory: half as many, and again, until they
	 * get through, as Chimera's; one alone killed says so in Chimera's words.
	 * A stand-in session: killed (137) unless it runs alone, or always. */
	{
		const fs::path log = dir / "sessions.log", script = dir / "session.sh";
		std::ofstream(script) << "#!/bin/sh\n"
			"spec=; out=; while [ $# -gt 0 ]; do case \"$1\" in --precompile) spec=$2; shift;; --cache-dir) out=$2; shift;; esac; shift; done\n"
			"echo \"$spec\" >> '" << log.string() << "'\n"
			"[ -n \"$ALWAYS\" ] && exit 137\n"
			"[ \"${spec#*/}\" != 1 ] && exit 137\n"
			"mkdir -p \"$out/synth\"\n"
			/* written whole and renamed into place: every session writes the same files, and
			 * a sha1sum must not read another session's half-written one (seen under load) */
			"for i in 0 1 2 3 4 5; do printf 'm%s' $i > \"$out/synth/module$i.bin.$$\"; mv -f \"$out/synth/module$i.bin.$$\" \"$out/synth/module$i.bin\"; "
			"echo \"[cache] stored synth/module$i.bin $(sha1sum \"$out/synth/module$i.bin\" | cut -d' ' -f1)\"; done\n";
		fs::permissions(script, fs::perms::owner_all);
		const fs::path other = dir / "other.testrom";
		{
			std::ifstream in(rom, std::ios::binary);
			std::ofstream out(other, std::ios::binary);
			out << in.rdbuf() << "another game";
		}
		wizard.compileRunner.set(script.string());
		/* counted at 1 GB a session, so a machine of any size runs more than one at first */
		wizard.compileSessionGigabytes.set(1);
		CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
		CHECK(wizard.run("addFile", {std::string("rom"), other.string()}, error).has_value());
		CHECK(wizard.compileAsked.get() && !wizard.compileReady.get());
		CHECK(wizard.run("compile", {}, error).has_value());
		CHECK(d.until([&] { return !wizard.compiling.get(); }, 60));
		const std::string specs = readFile(log);
		CHECK(wizard.compileReady.get() && specs.find("0/1\n") != std::string::npos);
		const int firstCount = std::atoi(specs.substr(specs.find('/') + 1).c_str());
		CHECK(firstCount == 1 || specs.find("0/" + std::to_string(std::max(1, firstCount / 2)) + "\n") != std::string::npos);
		std::printf("compile sessions tried: %s\n", std::regex_replace(specs, std::regex("\n"), " ").c_str());
		/* killed even alone: the person told what ran out */
		setenv("ALWAYS", "1", 1);
		fs::remove_all(dir / "compiled", ec);
		CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
		CHECK(wizard.run("addFile", {std::string("rom"), other.string()}, error).has_value());
		CHECK(wizard.run("compile", {}, error).has_value());
		CHECK(d.until([&] { return !wizard.compiling.get(); }, 60));
		unsetenv("ALWAYS");
		CHECK(!wizard.compileReady.get() && wizard.compileStatus.get().rfind("The computer ran out of memory while compiling. A compile session "
			"needs about 1 GB", 0) == 0);
		/* What the count says while sessions run (issue 618): sessions that
		 * all count the modules they share as done, at first knowing only part
		 * of what the game has, said "116 of 95". The numbers shown never have
		 * more done than the game has, the game's count never goes down, and
		 * there is progress before the end. */
		const fs::path progressScript = dir / "progress.sh";
		std::ofstream(progressScript) << "#!/bin/sh\n"
			"out=; while [ $# -gt 0 ]; do case \"$1\" in --cache-dir) out=$2; shift;; esac; shift; done\n"
			"mkdir -p \"$out/synth\"\n"
			"echo 'Precompiled 0/0 modules'; echo 'Precompiled 0/4 modules'\n"
			/* written whole and renamed into place: every session writes the same files, and
			 * a sha1sum must not read another session's half-written one (seen under load) */
			"for i in 0 1 2 3 4 5; do printf 'm%s' $i > \"$out/synth/module$i.bin.$$\"; mv -f \"$out/synth/module$i.bin.$$\" \"$out/synth/module$i.bin\"; "
			"echo \"[cache] stored synth/module$i.bin $(sha1sum \"$out/synth/module$i.bin\" | cut -d' ' -f1)\"; "
			"[ $i -lt 3 ] && echo \"Precompiled $((i + 1))/4 modules\" || echo \"Precompiled $((i + 1))/6 modules\"; done\n";
		fs::permissions(progressScript, fs::perms::owner_all);
		wizard.compileRunner.set(progressScript.string());
		fs::remove_all(dir / "compiled", ec);
		CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
		CHECK(wizard.run("addFile", {std::string("rom"), other.string()}, error).has_value());
		std::vector<std::pair<int, int>> seen;
		Connection watch = wizard.compileStatus.changed.connect([&] {
			int done = 0, total = 0;
			if (std::sscanf(wizard.compileStatus.get().c_str(), "Compiling %d of %d modules", &done, &total) == 2) seen.emplace_back(done, total);
		});
		CHECK(wizard.run("compile", {}, error).has_value());
		CHECK(d.until([&] { return !wizard.compiling.get(); }, 60));
		watch.disconnect();
		bool never = true, grew = true;
		int most = 0;
		for (size_t k = 0; k < seen.size(); k++)
		{
			never = never && seen[k].first <= seen[k].second;
			grew = grew && (k == 0 || seen[k].second >= seen[k - 1].second);
			most = std::max(most, seen[k].first);
		}
		CHECK(seen.size() > 2 && never && grew && most > 0);
		/* "ready" is worked out after the sessions end, when the page looks at
		 * the modules again: waited for, not read the moment compiling stops
		 * (it failed that way under load) */
		CHECK(d.until([&] { return wizard.compileReady.get(); }, 20));
		CHECK(wizard.compileDone.get() <= wizard.compileTotal.get() && wizard.compileTotal.get() == 6);
		std::printf("compile progress said %zu times, the most done %d of %d\n", seen.size(), most, static_cast<int>(wizard.compileTotal.get()));
	}
#endif
	fs::remove_all(dir, ec);
	return true;
}

bool newProjectWizard(const char *package, const char *rom, const char *slotsPackage)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(slotsPackage, ec) == 0 || ec)
	{
		std::printf("SKIP New Project: no slots package was made\n");
		return false;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-wizard-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "Cores");
	fs::create_directories(dir / "Firmware");
	fs::copy_file(package, dir / "Cores" / "synth-box.chimeraCore");
	fs::copy_file(slotsPackage, dir / "Cores" / "synth-slots.chimeraCore");
	const std::string game = (dir / "walker.testrom").string();
	fs::copy_file(rom, game);
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (dir / "Cores").string(), error);
	installed.set("firmwareFolder", (dir / "Firmware").string(), error);
	session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
		[&installed] { return installed.firmwareFolders(); });
	/* the installed cores' media recipes, as the Media Maker is given them */
	{
		const auto recipes = installed.mediaRecipes();
		CHECK(recipes.size() == 1 && recipes[0].label == "synthetic disc" && recipes[0].json.find("\"SYNTH.BIN\"") != std::string::npos);
	}
	NewProjectViewModel wizard(d, session, installed);
	auto cell = [&](const char *rowsName, int64_t row, int32_t column) {
		for (const auto &r : wizard.rowLists())
			if (r.name == rowsName) return r.model->cell(row, column);
		return Value{};
	};
	auto text = [&](const char *rowsName, int64_t row, int32_t column) {
		std::string t;
		fromValue(cell(rowsName, row, column), t);
		return t;
	};
	auto rowCount = [&](const char *rowsName) {
		for (const auto &r : wizard.rowLists())
			if (r.name == rowsName) return r.model->rowCount();
		return int64_t{-1};
	};
	auto settingNames = [&] {
		std::string out;
		for (int64_t r = 0; r < rowCount("settings"); r++) out += text("settings", r, 0) + " ";
		return out;
	};
	CHECK(wizard.coreNames.get() == "Synth\nSynth Slots");
	/* Chimera's list: a line a package, its version, its systems; only
	 * emulators here, so asking for games lists them still */
	CHECK(std::regex_match(wizard.coreLines.get(),
		std::regex("Synth  [0-9a-f]{8}( local)?  -  Synthetic Witness\nSynth Slots  [0-9a-f]{8}( local)?  -  Synthetic Witness, SynthB")));
	CHECK(wizard.coreLine.get() == -1 && wizard.kind.get() == "emulators");
	CHECK(wizard.run("chooseKind", {std::string("games")}, error).has_value() && wizard.coreLines.get().find("Synth Slots") != std::string::npos);
	CHECK(wizard.run("chooseKind", {std::string("emulators")}, error).has_value());
	CHECK(wizard.problems.get() == "Choose a core" && !wizard.ready.get());
	CHECK(!wizard.run("addFile", {std::string("rom"), game}, error) && error == "choose a core first");

	/* a package of one kind of file: the game */
	CHECK(wizard.run("chooseCore", {std::string("Synth")}, error).has_value());
	CHECK(rowCount("slots") == 1 && text("slots", 0, 0) == "rom" && text("slots", 0, 4) == ".testrom" && text("slots", 0, 9) == "*.testrom");
	/* the package put in the place of another while the program runs, as a
	 * newer one is (issue 423): the wizard looks at the folder again and
	 * starts over with it, where it kept the one gone */
	{
		const int64_t line = wizard.coreLine.get();
		fs::rename(dir / "Cores" / "synth-box.chimeraCore", dir / "Cores" / "synth-box-newer.chimeraCore");
		CHECK(wizard.run("refresh", {}, error).has_value());
		CHECK(wizard.core.get() == "Synth" && wizard.coreLine.get() == line && installed.count.get() == 2);
		error.clear();
		CHECK(wizard.run("chooseCoreLine", {line}, error).has_value() && error.empty());
		fs::rename(dir / "Cores" / "synth-box-newer.chimeraCore", dir / "Cores" / "synth-box.chimeraCore");
		CHECK(wizard.run("refresh", {}, error).has_value() && wizard.core.get() == "Synth" && wizard.coreLine.get() == line);
		CHECK(wizard.run("chooseCore", {std::string("Synth")}, error).has_value());
	}
	CHECK(wizard.problems.get() == "Game: a file is needed" && wizard.machines.get().empty());
	/* the wizard's pages, in Chimera's words: the files page asked, what keeps it from going on */
	CHECK(wizard.filesAsked.get() && wizard.filesComplaint.get() == "Game: needs exactly one, has 0" && text("slots", 0, 10) == "exactly one");
	CHECK(!wizard.firmwareAsked.get() && wizard.firmwareMissing.get().empty());
	std::ofstream(dir / "notes.txt") << "not a game";
	/* a file of a kind no slot takes is refused, saying what the slot takes (issue 664, user-decided 2026-11-27) */
	CHECK(!wizard.run("addFile", {std::string("rom"), (dir / "notes.txt").string()}, error) &&
		error == "notes.txt is not a kind of file this core takes. Game takes .testrom files.");
	CHECK(wizard.filesComplaint.get() == "Game: needs exactly one, has 0");
	const int64_t madeBefore = wizard.made.get();
	/* more than the slot takes is said at Next */
	fs::copy_file(game, dir / "second.testrom");
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), (dir / "second.testrom").string()}, error).has_value() && wizard.filesComplaint.get() == "Game: takes exactly one, has 2");
	CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{1}}, error).has_value());
	CHECK(wizard.ready.get() && wizard.problems.get().empty() && wizard.status.get().empty());
	CHECK(wizard.filesComplaint.get().empty());
	/* the same file again: nothing to do */
	{
		int64_t n = 0;
		CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value() && fromValue(cell("slots", 0, 8), n) && n == 1);
	}
	CHECK(text("slots", 0, 7) == "walker.testrom");
	CHECK(settingNames() == "initFillByte ");
	/* a core that declares no renderer draws one way */
	CHECK(wizard.renderers.get() == "Software (Native)" && wizard.renderer.get() == 0);
	CHECK(!wizard.run("set", {std::string("initFillByte"), int64_t{300}}, error) && error == "initFillByte goes from 0 to 255");
	CHECK(wizard.run("set", {std::string("initFillByte"), int64_t{7}}, error).has_value());
	wizard.set("title", std::string("down the corridor"), error);
	const fs::path plain = dir / "walker.chimeraProject";
	CHECK(wizard.run("create", {plain.string()}, error).has_value());
	CHECK(d.until([&] { return session.isOpen.get() && session.projectPath.get() == plain.string(); }, 60));
	CHECK(wizard.made.get() == madeBefore + 1 && !wizard.making.get() && !wizard.filesRefused.get());
	{
		const std::string project = projectText(plain);
		CHECK(std::regex_search(project, std::regex("\"initFillByte\"\\s*:\\s*7[^0-9]")));
		CHECK(project.find("down the corridor") != std::string::npos && project.find("walker.testrom") != std::string::npos);
		CHECK(project.find("\"Platform\"") == std::string::npos);
	}
	CHECK(session.projectTitle.get() == "down the corridor" && session.coreName.get() == "Synth");
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* when the machine's clock starts (issue 366): the sandbox's own at first, written as Chimera's
	 * row writes it; a time that is not one refused at Create; another reaching the machine */
	CHECK(wizard.clockStart.get() == "2017-05-27 12:44:28" && NewProjectViewModel::parseClockText("2017-05-27 12:44:28") == 1495889068);
	CHECK(NewProjectViewModel::parseClockText(" 2030-01-02 03:04:05 ") == 1893553445 && NewProjectViewModel::clockText(1893553445) == "2030-01-02 03:04:05");
	CHECK(NewProjectViewModel::parseClockText("2200-01-01 00:00:00") == 7258118400 && !NewProjectViewModel::parseClockText("2200-01-01 00:00:01"));
	CHECK(!NewProjectViewModel::parseClockText("2023-02-29 00:00:00") && NewProjectViewModel::parseClockText("2024-02-29 23:59:59") == 1709251199);
	CHECK(!NewProjectViewModel::parseClockText("1969-12-31 23:59:59") && !NewProjectViewModel::parseClockText("2030-01-02T03:04:05"));
	{
		const std::string bytes = readFile(game);
		std::ofstream(dir / "clock.testrom", std::ios::binary) << bytes << "CLOCKTEST";
		CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
		CHECK(wizard.run("addFile", {std::string("rom"), (dir / "clock.testrom").string()}, error).has_value());
		wizard.clockStart.set("tomorrow");
		const fs::path clocked = dir / "clock.chimeraProject";
		CHECK(!wizard.run("create", {clocked.string()}, error) &&
			error == "the machine's clock start is not a time written as 2017-05-27 12:44:28, between 1970 and 2200 (UTC)");
		wizard.clockStart.set("2030-01-02 03:04:05");
		CHECK(wizard.run("create", {clocked.string()}, error).has_value());
		CHECK(d.until([&] { return session.isOpen.get() && session.projectPath.get() == clocked.string(); }, 60));
		CHECK(std::regex_search(projectText(clocked), std::regex("\"clockStart\"\\s*:\\s*\"2030-01-02T03:04:05Z\"")));
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == 1; }, 20));
		const std::vector<uint8_t> ram = session.readDomain("RAM");
		uint64_t seconds = 0;
		if (ram.size() >= 4096) std::memcpy(&seconds, ram.data() + 4088, 8);
		/* the clock has gone on a frame's worth at most from where it started */
		CHECK(seconds >= 1893553445 && seconds <= 1893553446);
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		wizard.clockStart.set("2017-05-27 12:44:28");
		CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
		CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value());
	}
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));

	/* two boards: each its own kinds of file, settings and firmware */
	CHECK(wizard.run("chooseCore", {std::string("Synth Slots")}, error).has_value());
	CHECK(wizard.machines.get() == "Board A\nBoard B" && wizard.machine.get() == 0);
	bool exposed = false;
	/* presets: the ones for this board, written as typed in, the board and
	 * a name no setting has left out and named */
	CHECK(rowCount("presets") == 1 && text("presets", 0, 1) == "Full fill");
	CHECK(wizard.run("applyPreset", {std::string("full")}, error).has_value());
	CHECK(wizard.status.get() == "Applied \"Full fill\": 1 setting; this machine has no setting named nope." && wizard.machine.get() == 0);
	/* still board A: its presets, its cartridge slot */
	CHECK(rowCount("presets") == 1);
	fromValue(cell("slots", 0, 6), exposed);
	CHECK(exposed);
	{
		int64_t v = -1;
		for (int64_t r = 0; r < rowCount("settings"); r++)
			if (text("settings", r, 0) == "initFillByte") fromValue(cell("settings", r, 3), v);
		CHECK(v == 255);
	}
	CHECK(!wizard.run("applyPreset", {std::string("fast")}, error) && error == "no preset fast for this machine");
	CHECK(wizard.problems.get() == "One of these is needed: Cartridge, Disks");
	CHECK(wizard.filesComplaint.get() == "at least one file is needed across: Cartridge, Disks");
	fromValue(cell("slots", 0, 6), exposed);
	CHECK(exposed && rowCount("firmware") == 0);
	CHECK(settingNames() == "initFillByte port ");
	/* the renderer is asked beside the machine, named for what it is; a
	 * hardware one says what it costs */
	CHECK(wizard.renderers.get() == "Software (Native)\nHardware (OpenGL)" && wizard.renderer.get() == 0 && wizard.rendererCaveat.get().empty());
	CHECK(wizard.run("chooseRenderer", {int64_t{1}}, error).has_value() && wizard.renderer.get() == 1);
	CHECK(wizard.rendererCaveat.get().rfind("Hardware renderers use your PC's GPU: fast, but the picture is drawn outside the savestate", 0) == 0);
	CHECK(!wizard.run("chooseRenderer", {int64_t{2}}, error) && error == "no renderer 2");
	CHECK(wizard.run("chooseRenderer", {int64_t{0}}, error).has_value() && wizard.rendererCaveat.get().empty());
	/* a board narrows what a setting offers and starts it on (board A: the
	 * mouse by default; board B: no mouse, and nothing by default) */
	auto portCell = [&](int32_t column) {
		for (int64_t r = 0; r < rowCount("settings"); r++)
			if (text("settings", r, 0) == "port") return text("settings", r, column);
		return std::string("no port");
	};
	CHECK(portCell(3) == "mouse" && portCell(4) == "pad\nmouse\nnone");
	/* the disk slot takes the kinds of disk this board claims */
	CHECK(text("slots", 1, 4) == ".dsk" && text("slots", 1, 9) == "*.dsk");
	CHECK(wizard.run("chooseMachine", {int64_t{1}}, error).has_value() && wizard.machine.get() == 1);
	CHECK(text("slots", 1, 4) == ".cue, .img");
	std::ofstream(dir / "disk3.dsk") << "board A's kind of disk";
	CHECK(!wizard.run("addFile", {std::string("disk"), (dir / "disk3.dsk").string()}, error) &&
		error == "disk3.dsk is not a kind of file this core takes. Disks takes .cue, .img files.");
	fromValue(cell("slots", 0, 6), exposed);
	CHECK(!exposed && settingNames() == "initFillByte diskSpeed port ");
	CHECK(portCell(3) == "none" && portCell(4) == "pad\nnone");
	CHECK(!wizard.run("set", {std::string("port"), std::string("mouse")}, error) && error == "mouse is not one of port's options");
	CHECK(rowCount("presets") == 2 && wizard.run("applyPreset", {std::string("fast")}, error).has_value());
	{
		int64_t v = -1;
		for (int64_t r = 0; r < rowCount("settings"); r++)
			if (text("settings", r, 0) == "diskSpeed") fromValue(cell("settings", r, 3), v);
		CHECK(v == 4);
	}
	CHECK(!wizard.run("addFile", {std::string("rom"), game}, error) && error == "Cartridge does not go with the files or the machine chosen");
	CHECK(rowCount("firmware") == 1 && text("firmware", 0, 1) == "Board B BIOS");
	/* a file goes only in a slot that takes its kind, when another slot does
	 * (issue 664): on board B the game is the Extras' kind; on board A the
	 * Extras are closed and the disks do not take theirs */
	CHECK(!wizard.run("addFile", {std::string("disk"), game}, error) && error == "walker.testrom does not go in Disks: Extras takes it. Add it to Extras.");
	CHECK(wizard.run("addFile", {std::string("extra"), game}, error).has_value() && error.empty());
	CHECK(wizard.run("removeFile", {std::string("extra"), int64_t{0}}, error).has_value());
	CHECK(wizard.run("chooseMachine", {int64_t{0}}, error).has_value());
	std::ofstream(dir / "thing.xtra") << "an extra";
	std::ofstream(dir / "thing.lone") << "a lone one";
	CHECK(!wizard.run("addFile", {std::string("disk"), (dir / "thing.xtra").string()}, error) &&
		error == "thing.xtra does not go in Disks. It goes in Extras, which the machine chosen does not use.");
	/* files left in a slot the machine closes: where they go, said in words */
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("lone"), (dir / "thing.lone").string()}, error).has_value());
	CHECK(wizard.run("chooseMachine", {int64_t{1}}, error).has_value());
	CHECK(wizard.problems.get().find("Cartridge holds .testrom files, which go in Extras: take them out of Cartridge and add them to Extras.") != std::string::npos);
	CHECK(wizard.problems.get().find("Lone holds .lone files, which no slot of the machine chosen takes: take them out of Lone.") != std::string::npos);
	CHECK(!wizard.run("create", {(dir / "stuck.chimeraProject").string()}, error) && error.rfind("The project cannot be made yet: ", 0) == 0);
	CHECK(wizard.run("chooseMachine", {int64_t{0}}, error).has_value());
	CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
	CHECK(wizard.run("removeFile", {std::string("lone"), int64_t{0}}, error).has_value());
	CHECK(wizard.run("chooseMachine", {int64_t{1}}, error).has_value());
	CHECK(wizard.problems.get() == "One of these is needed: Disks\nBoard B BIOS: not found in the firmware folder; choose its file");
	/* the firmware page: asked, its columns and what is missing in Chimera's words */
	CHECK(wizard.firmwareAsked.get() && wizard.firmwareMissing.get() == "Board B BIOS");
	/* the fast disks' own BIOS, of the two entries named bios (issue 390) */
	CHECK(text("firmware", 0, 5) == "Board B BIOS  (fast disks)" && text("firmware", 0, 6) == "boardbfast.bin" && text("firmware", 0, 8) == "not found");
	/* a cue whose track is not beside it is said at once; names a slot asks for */
	std::ofstream(dir / "disk1.cue") << "FILE \"disk1.bin\" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n";
	CHECK(!wizard.run("addFile", {std::string("disk"), (dir / "disk1.cue").string()}, error) && error == "disk1.cue references disk1.bin, which is not next to it - a cue's files are added together");
	std::ofstream(dir / "disk1.bin") << "the first disk's track";
	CHECK(wizard.run("addFile", {std::string("disk"), (dir / "disk1.cue").string()}, error).has_value());
	std::ofstream(dir / "game.img") << "a disk by another name";
	CHECK(!wizard.run("addFile", {std::string("disk"), (dir / "game.img").string()}, error) && error == "game.img: A disk is called disk, a number and .cue, .img or .dsk.");
	std::ofstream(dir / "disk2.img") << "the second disk";
	CHECK(wizard.run("addFile", {std::string("disk"), (dir / "disk2.img").string()}, error).has_value());
	CHECK(wizard.run("moveFile", {std::string("disk"), int64_t{1}, int64_t{0}}, error).has_value() && text("slots", 1, 7) == "disk2.img\ndisk1.cue");
	CHECK(wizard.run("set", {std::string("diskSpeed"), int64_t{3}}, error).has_value());
	CHECK(rowCount("firmware") == 1 && text("firmware", 0, 5) == "Board B BIOS" && text("firmware", 0, 6) == "boardb.bin");
	CHECK(!wizard.run("set", {std::string("board"), std::string("a")}, error));
	/* the core is asked about the game with what is chosen so far: the slot
	 * map, the other files and a cue's tracks, the settings */
	CHECK(wizard.run("moveFile", {std::string("disk"), int64_t{1}, int64_t{0}}, error).has_value());
	CHECK(wizard.suggestion.get().find(" It sees 2 disks and the track of disk1.cue, at disk speed 3.") != std::string::npos);
	CHECK(wizard.run("moveFile", {std::string("disk"), int64_t{1}, int64_t{0}}, error).has_value() && text("slots", 1, 7) == "disk2.img\ndisk1.cue");
	/* the file moved stays picked, and one removed leaves another picked (issue 657) */
	auto pickedFile = [&] {
		int64_t at = -2;
		fromValue(cell("slots", 1, 12), at);
		return at;
	};
	CHECK(pickedFile() == 0);
	CHECK(wizard.run("pickFile", {std::string("disk"), int64_t{1}}, error).has_value() && pickedFile() == 1);
	CHECK(!wizard.run("pickFile", {std::string("disk"), int64_t{5}}, error) && pickedFile() == 1);
	CHECK(wizard.run("moveFile", {std::string("disk"), int64_t{1}, int64_t{0}}, error).has_value() && pickedFile() == 0 &&
		text("slots", 1, 7) == "disk1.cue\ndisk2.img");
	CHECK(wizard.run("moveFile", {std::string("disk"), int64_t{0}, int64_t{1}}, error).has_value() && pickedFile() == 1 &&
		text("slots", 1, 7) == "disk2.img\ndisk1.cue");
	/* files given together are added in the order of their names, whatever order they came in (issue 658) */
	for (const char *n : {"disk3.img", "disk10.img", "disk20.cue"}) std::ofstream(dir / n) << n;
	CHECK(wizard.run("addFiles", {std::string("disk"), (dir / "disk20.cue").string(), (dir / "disk10.img").string(), (dir / "disk3.img").string()}, error)
			  .has_value() &&
		text("slots", 1, 7) == "disk2.img\ndisk1.cue\ndisk3.img\ndisk10.img\ndisk20.cue");
	CHECK(NewProjectViewModel::naturalCompare("Disc 2", "Disc 10") < 0 && NewProjectViewModel::naturalCompare("Disc 10", "Disc 2") > 0 &&
		NewProjectViewModel::naturalCompare("disc 2", "DISC 2") == 0 && NewProjectViewModel::naturalCompare("a", "B") < 0 &&
		NewProjectViewModel::naturalCompare("Disc 02", "Disc 10") < 0 && NewProjectViewModel::naturalCompare("Disc", "Disc 1") < 0);
	/* removing leaves the one that took its place picked, the last when it was the last, none when the list is empty */
	CHECK(wizard.run("pickFile", {std::string("disk"), int64_t{1}}, error).has_value());
	CHECK(wizard.run("removeFile", {std::string("disk"), int64_t{1}}, error).has_value() && pickedFile() == 1 &&
		text("slots", 1, 7) == "disk2.img\ndisk3.img\ndisk10.img\ndisk20.cue");
	CHECK(wizard.run("pickFile", {std::string("disk"), int64_t{3}}, error).has_value());
	CHECK(wizard.run("removeFile", {std::string("disk"), int64_t{3}}, error).has_value() && pickedFile() == 2);
	for (int i = 0; i < 3; i++) CHECK(wizard.run("removeFile", {std::string("disk"), int64_t{0}}, error).has_value());
	CHECK(pickedFile() == -1 && text("slots", 1, 7).empty());
	/* put back as they were for what follows */
	CHECK(wizard.run("addFile", {std::string("disk"), (dir / "disk2.img").string()}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("disk"), (dir / "disk1.cue").string()}, error).has_value() && text("slots", 1, 7) == "disk2.img\ndisk1.cue");
	/* the firmware found by scanning a folder: by the name it declares,
	 * below the folder only when asked; a folder that has it becomes the
	 * firmware folder when the one set is not there */
	fs::create_directories(dir / "scan" / "deeper");
	std::ofstream(dir / "scan" / "deeper" / "boardb.bin") << "a board B BIOS, by its name";
	installed.set("firmwareFolder", (dir / "nowhere").string(), error);
	CHECK(wizard.run("scanFolder", {(dir / "scan").string(), false}, error).has_value());
	CHECK(wizard.status.get() == "scanned 0 files; nothing new matched" && !wizard.ready.get());
	CHECK(wizard.run("scanFolder", {(dir / "scan").string(), true}, error).has_value());
	CHECK(wizard.status.get() == "scanned 1 file; 1 requirement resolved" && wizard.ready.get());
	CHECK(wizard.firmwareMissing.get().empty() && text("firmware", 0, 8) == "found: boardb.bin");
	CHECK(text("firmware", 0, 2) == (dir / "scan" / "deeper" / "boardb.bin").string() && text("firmware", 0, 3) == "chosen");
	CHECK(installed.firmwareFolder.get() == (dir / "scan").string());
	/* Clear takes it away until the page is shown again, when what is found is found again */
	CHECK(wizard.run("clearFirmware", {std::string("bios")}, error).has_value() && wizard.firmwareMissing.get() == "Board B BIOS" &&
		text("firmware", 0, 8) == "not found" && !wizard.ready.get());
	CHECK(wizard.run("firmwarePage", {}, error).has_value() && wizard.firmwareMissing.get().empty());
	installed.set("firmwareFolder", (dir / "Firmware").string(), error);
	/* the folder scanned is looked in from now on, as Chimera's is: what
	 * was chosen there, forgotten, is found there again */
	const std::string scanned = (dir / "scan" / "deeper" / "boardb.bin").string();
	wizard.run("forgetFirmware", {std::string("bios")}, error);
	CHECK(wizard.ready.get() && text("firmware", 0, 2) == scanned && text("firmware", 0, 3) != "chosen");
	/* the firmware: chosen by hand, forgotten, then found in the folder */
	std::ofstream(dir / "mybios.bin") << "a board B BIOS";
	CHECK(wizard.run("chooseFirmware", {std::string("bios"), (dir / "mybios.bin").string()}, error).has_value());
	CHECK(text("firmware", 0, 2) == (dir / "mybios.bin").string() && text("firmware", 0, 3) == "chosen" && wizard.ready.get());
	wizard.run("forgetFirmware", {std::string("bios")}, error);
	CHECK(text("firmware", 0, 2) == scanned);
	wizard.run("chooseFirmware", {std::string("bios"), (dir / "mybios.bin").string()}, error);
	const fs::path boardB = dir / "boardb.chimeraProject";
	CHECK(wizard.run("create", {boardB.string(), false}, error).has_value());
	CHECK(d.until([&] { return wizard.status.get() == "Made " + boardB.string(); }, 30));
	{
		const std::string project = projectText(boardB);
		char sha[41];
		uint64_t len = 0;
		ce_sha1_file((dir / "mybios.bin").string().c_str(), sha, &len);
		CHECK(project.find("Platform") == std::string::npos && std::regex_search(project, std::regex("\"diskSpeed\"\\s*:\\s*3[^0-9]")));
		CHECK(std::regex_search(project, std::regex("\"board\"\\s*:\\s*\"b\"")));
		CHECK(project.find(sha) != std::string::npos || project.find(lower(sha)) != std::string::npos);
		const size_t d2 = project.find("disk2.img"), d1 = project.find("disk1.cue"), track = project.find("disk1.bin");
		CHECK(d2 != std::string::npos && d1 != std::string::npos && track != std::string::npos && d2 < d1);
		CHECK(project.find("\"support\"") != std::string::npos);
	}
	CHECK(!session.isOpen.get());
	/* board A with its cartridge: made and opened, and it plays; the core
	 * suggests a setting for the game, which is applied, and taken back
	 * when the game is taken out */
	CHECK(wizard.run("chooseMachine", {int64_t{0}}, error).has_value());
	auto fillNow = [&] {
		int64_t v = -1;
		for (int64_t r = 0; r < rowCount("settings"); r++)
			if (text("settings", r, 0) == "initFillByte") fromValue(cell("settings", r, 3), v);
		return v;
	};
	CHECK(wizard.run("removeFile", {std::string("disk"), int64_t{1}}, error).has_value());
	CHECK(wizard.run("removeFile", {std::string("disk"), int64_t{0}}, error).has_value());
	CHECK(wizard.suggestion.get().empty());
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value() && wizard.ready.get());
	CHECK(wizard.suggestion.get() == "The synthetic core suggests a fill of 9.\nApplied below: Initial RAM Fill." && fillNow() == 9);
	/* the game's own setting comes after the package's; one by a package
	 * setting's name is not the game's to declare */
	auto settingRow = [&](const std::string &name) {
		for (int64_t r = 0; r < rowCount("settings"); r++)
			if (text("settings", r, 0) == name) return r;
		return int64_t{-1};
	};
	auto firmwareRow = [&](const std::string &id) {
		for (int64_t r = 0; r < rowCount("firmware"); r++)
			if (text("firmware", r, 0) == id) return r;
		return int64_t{-1};
	};
	CHECK(settingRow("gameLogo") == rowCount("settings") - 1 && text("settings", settingRow("gameLogo"), 1) == "Game Logo");
	CHECK(settingNames().find("initFillByte") == settingNames().rfind("initFillByte") && text("settings", settingRow("initFillByte"), 1) == "Initial RAM Fill");
	CHECK(fillNow() == 9);
	/* its own firmware, needed with its setting on; one by a package
	 * firmware's id is not the game's */
	CHECK(firmwareRow("gamelogo") < 0 && firmwareRow("bios") < 0);
	CHECK(wizard.run("set", {std::string("gameLogo"), std::string("on")}, error).has_value());
	CHECK(firmwareRow("gamelogo") >= 0 && text("firmware", firmwareRow("gamelogo"), 1) == "Game logo" && firmwareRow("bios") < 0);
	CHECK(!wizard.ready.get() && wizard.problems.get().find("Game logo") != std::string::npos);
	/* another game takes them away */
	CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
	CHECK(wizard.suggestion.get().empty() && fillNow() == 0);
	CHECK(settingRow("gameLogo") < 0 && firmwareRow("gamelogo") < 0);
	/* the same game again: its setting as it was left */
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value() && fillNow() == 9);
	CHECK(settingRow("gameLogo") >= 0 && firmwareRow("gamelogo") >= 0 && !wizard.ready.get());
	/* a file put into another slot after the game: the core is asked again
	 * with it (the note now counts the disk); what the person set stays, and
	 * taking the file out asks again without it (#626) */
	CHECK(wizard.run("set", {std::string("initFillByte"), int64_t{5}}, error).has_value() && fillNow() == 5);
	CHECK(wizard.run("addFile", {std::string("disk"), (dir / "disk3.dsk").string()}, error).has_value());
	CHECK(wizard.suggestion.get().find(" It sees 1 disk") != std::string::npos);
	CHECK(fillNow() == 5 && settingRow("gameLogo") >= 0);
	CHECK(wizard.run("removeFile", {std::string("disk"), int64_t{0}}, error).has_value());
	CHECK(wizard.suggestion.get().find(" It sees") == std::string::npos && fillNow() == 5);
	/* a value never touched is suggested again with the new files */
	CHECK(wizard.run("set", {std::string("initFillByte"), int64_t{9}}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("disk"), (dir / "disk3.dsk").string()}, error).has_value() && fillNow() == 9);
	CHECK(wizard.run("removeFile", {std::string("disk"), int64_t{0}}, error).has_value() && fillNow() == 9);
	/* with its logo on, the game starts only with the logo given: the open
	 * asks the core again what the game needs */
	std::ofstream(dir / "mylogo.bin") << "a game's logo";
	CHECK(wizard.run("chooseFirmware", {std::string("gamelogo"), (dir / "mylogo.bin").string()}, error).has_value() && wizard.ready.get());
	/* made as Chimera makes one: opened, and written nowhere until its first
	 * save, which says where it goes */
	const fs::path boardA = dir / "boarda.chimeraProject";
	CHECK(wizard.run("create", {}, error).has_value());
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 60));
	CHECK(session.projectPath.get().empty() && session.coreName.get() == "Synth Slots");
	CHECK(wizard.status.get() == "Made a new project: it is written when it is first saved");
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 1; }, 20));
	CHECK(!session.run("saveProject", {}, error) && error == "this project has not been saved yet: say where it goes");
	/* Save Project As proposes the game's name in the folder given (the
	 * Movies folder), and once saved the project's own file (issue 399) */
	auto suggested = [&] {
		std::string at;
		fromValue(session.run("suggestedProjectFile", {(dir / "movies").string()}, error).value_or(Value()), at);
		return at;
	};
	CHECK(suggested() == (dir / "movies" / "walker.chimeraProject").string());
	CHECK(session.run("saveProject", {boardA.string()}, error).has_value());
	CHECK(d.until([&] { return session.projectPath.get() == boardA.string(); }, 20));
	CHECK(suggested() == boardA.string());
	CHECK(std::regex_search(projectText(boardA), std::regex("\"gameLogo\"\\s*:\\s*\"on\"")));
	/* the renderer, asked apart, is recorded like any setting */
	CHECK(std::regex_search(projectText(boardA), std::regex("\"renderer\"\\s*:\\s*\"software\"")));
	CHECK(session.recentProjects.get().rfind(boardA.string(), 0) == 0);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* a software renderer asks the engine for no GPU, and a hardware one for
	 * the GPU bridge, as Chimera asks (a Ruffle project failed without it) */
	CHECK(ce_gl_requested() == 0);
	const fs::path boardHw = dir / "boardhw.chimeraProject";
	{
		/* the same project with a hardware renderer, saved as Chimera saves one */
		const char *err = nullptr;
		ce_project *hw = ce_project_open(boardA.string().c_str(), &err);
		CHECK(hw != nullptr);
		if (hw != nullptr)
		{
			uint64_t len = 0;
			const char *was = ce_project_settings_text(hw, &len);
			const std::string settings = std::regex_replace(std::string(was, static_cast<size_t>(len)),
				std::regex("\"renderer\"(\\s*:\\s*)\"software\""), "\"renderer\"$1\"opengl-hw\"");
			CHECK(ce_project_set_settings_text(hw, settings.c_str(), &err) == 0);
			CHECK(ce_project_save(hw, boardHw.string().c_str(), &err) == 0);
			ce_project_free(hw);
		}
	}
	CHECK(session.run("openProject", {boardHw.string()}, error).has_value());
	CHECK(d.until([&] { return session.isOpen.get() && session.projectPath.get() == boardHw.string(); }, 60));
	CHECK(ce_gl_requested() == 1);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	ce_gl_request(0);
	/* File > Project Settings (Chimera issue 370): the open project's settings
	 * and clock changed; the machine starts again with them at frame 0, and
	 * the project, unsaved, writes them */
	{
		SettingsViewModel projectSettings(d, session);
		CHECK(session.run("openProject", {boardA.string()}, error).has_value());
		CHECK(d.until([&] { return session.isOpen.get() && session.projectPath.get() == boardA.string() && projectSettings.shown.get() > 0; }, 60));
		RowModel *rows = nullptr;
		for (const auto &r : projectSettings.rowLists())
			if (r.name == "settings") rows = r.model;
		CHECK(rows != nullptr);
		auto rowOf = [&](const std::string &name) {
			for (int64_t i = 0; rows != nullptr && i < rows->rowCount(); i++)
			{
				const Value cell = rows->cell(i, SettingsViewModel::kName);
				if (const std::string *n = std::get_if<std::string>(&cell); n != nullptr && *n == name) return i;
			}
			return int64_t{-1};
		};
		/* the renderer is there; the machine, which goes with the files, is not */
		CHECK(rowOf("renderer") >= 0 && rowOf("initFillByte") >= 0 && rowOf("board") < 0);
		CHECK(!projectSettings.changed.get() && !projectSettings.canRestart.get() && projectSettings.restartNote.get() == "Nothing is changed yet.");
		/* the value it has, typed back, is no change */
		const Value fill = rows->cell(rowOf("initFillByte"), SettingsViewModel::kValue);
		CHECK(projectSettings.run("set", {std::string("initFillByte"), fill}, error).has_value() && !projectSettings.changed.get());
		CHECK(projectSettings.run("set", {std::string("initFillByte"), int64_t{3}}, error).has_value() && projectSettings.canRestart.get());
		projectSettings.clockStart.set("not a date");
		CHECK(!projectSettings.canRestart.get() && projectSettings.restartNote.get().rfind("The clock's start reads", 0) == 0);
		projectSettings.clockStart.set("2001-02-03 04:05:06");
		CHECK(projectSettings.canRestart.get());
		for (int i = 0; i < 3; i++) session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == 3; }, 20));
		CHECK(projectSettings.run("restartWith", {}, error).has_value());
		CHECK(d.until([&] { return session.isOpen.get() && session.frame.get() == 0 && !projectSettings.changed.get() &&
			projectSettings.clockStart.get() == "2001-02-03 04:05:06"; }, 60));
		CHECK(session.unsaved.get() && std::get<int64_t>(rows->cell(rowOf("initFillByte"), SettingsViewModel::kValue)) == 3);
		const fs::path boardSet = dir / "boardset.chimeraProject";
		CHECK(session.run("saveProject", {boardSet.string()}, error).has_value());
		CHECK(d.until([&] { return session.projectPath.get() == boardSet.string() && !session.unsaved.get(); }, 20));
		CHECK(std::regex_search(projectText(boardSet), std::regex("\"initFillByte\"\\s*:\\s*3")));
		CHECK(std::regex_search(projectText(boardSet), std::regex("\"clockStart\"\\s*:\\s*\"2001-02-03T04:05:06Z\"")));
		/* board A the last project opened again, for what follows */
		CHECK(session.run("openProject", {boardA.string()}, error).has_value());
		CHECK(d.until([&] { return session.isOpen.get() && session.projectPath.get() == boardA.string(); }, 60));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	/* opened again on that project's answers, whatever the form held since:
	 * its core, machine, files and settings - its own, so the suggestion is
	 * not put over them - and its firmware found where it was chosen */
	CHECK(wizard.run("chooseCore", {std::string("Synth")}, error).has_value());
	CHECK(wizard.run("openOnLastProject", {}, error).has_value());
	CHECK(wizard.core.get() == "Synth Slots" && wizard.machine.get() == 0 && rowCount("slots") >= 1);
	CHECK(text("slots", 0, 7) == "walker.testrom" && fillNow() == 9);
	CHECK(settingRow("gameLogo") >= 0 && text("settings", settingRow("gameLogo"), 3) == "on");
	CHECK(wizard.suggestion.get() == "The synthetic core suggests a fill of 9.\nThis project's own settings are kept.");
	CHECK(firmwareRow("gamelogo") >= 0 && text("firmware", firmwareRow("gamelogo"), 2) == (dir / "mylogo.bin").string() && wizard.ready.get());
	/* another game: what the core suggested for the project's game comes out
	 * where it still sits - not where the person moved it - and that game's
	 * own setting goes with it (Chimera issue 214) */
	const std::string nofill = (dir / "nofill.testrom").string();
	fs::copy_file(game, nofill);
	std::ofstream(nofill, std::ios::binary | std::ios::app) << "NOFILL";
	auto otherGame = [&] {
		return wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value() &&
			wizard.run("addFile", {std::string("rom"), nofill}, error).has_value();
	};
	CHECK(wizard.run("set", {std::string("initFillByte"), int64_t{5}}, error).has_value());
	CHECK(otherGame() && fillNow() == 5);
	CHECK(wizard.run("openOnLastProject", {}, error).has_value() && fillNow() == 9);
	CHECK(otherGame() && fillNow() == 0);
	CHECK(wizard.suggestion.get() == "The synthetic core suggests nothing for this game.");
	CHECK(settingRow("gameLogo") < 0 && firmwareRow("gamelogo") < 0);
	/* the project's game back is a game like any other now: its suggestion
	 * is applied, and its own setting starts from its default */
	CHECK(wizard.run("removeFile", {std::string("rom"), int64_t{0}}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value() && fillNow() == 9);
	CHECK(settingRow("gameLogo") >= 0 && text("settings", settingRow("gameLogo"), 3) == "off");
	/* started from a file, as a file dropped on Chimera's window: the first
	 * core that takes its kind, the file in its slot - in place of the one
	 * there when the slot holds no more */
	CHECK(wizard.run("startFrom", {game}, error).has_value() && wizard.core.get() == "Synth" && text("slots", 0, 7) == "walker.testrom");
	CHECK(wizard.run("startFrom", {nofill}, error).has_value() && wizard.core.get() == "Synth" && text("slots", 0, 7) == "nofill.testrom");
	CHECK(!wizard.run("startFrom", {(dir / "notes.txt").string()}, error) && error == "no installed core takes .txt files");
	/* a core the last project was made with opens on its answers first, but
	 * another game's files are not this one's (issue 398): only the game */
	CHECK(wizard.run("startFrom", {(dir / "disk3.dsk").string()}, error).has_value());
	CHECK(wizard.core.get() == "Synth Slots" && wizard.machine.get() == 0 && text("slots", 0, 7) == "" && text("slots", 1, 7) == "disk3.dsk");
	CHECK(wizard.suggestion.get() == "The synthetic core suggests a fill of 9. It sees 1 disk, at disk speed 1.\nApplied below: Initial RAM Fill.");
	/* one of the last project's own files is the same game again, and brings
	 * back the rest of its files: a board A project of the game and a disk,
	 * then its disk dropped */
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value() && wizard.ready.get());
	CHECK(wizard.run("create", {}, error).has_value());
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 60));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	CHECK(wizard.run("startFrom", {(dir / "disk3.dsk").string()}, error).has_value());
	CHECK(wizard.core.get() == "Synth Slots" && text("slots", 0, 7) == "walker.testrom" && text("slots", 1, 7) == "disk3.dsk");
	std::ofstream(dir / "disk4.dsk") << "another board A game";
	CHECK(wizard.run("startFrom", {(dir / "disk4.dsk").string()}, error).has_value());
	CHECK(text("slots", 0, 7) == "" && text("slots", 1, 7) == "disk4.dsk");
	/* nothing to make until everything is there */
	CHECK(wizard.run("chooseCore", {std::string("Synth")}, error).has_value());
	CHECK(!wizard.run("create", {(dir / "never.chimeraProject").string()}, error) && error == "The project cannot be made yet: Game: a file is needed");
	removeTree(dir);
	return true;
}

/* A firmware with a hash names one exact file. Another file is refused,
 * except by a game core, which takes a file of the person's own and pins
 * that file's hash in the project */
bool customFirmware(const char *rom, const char *hashedPackage, const char *gamePackage)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(hashedPackage, ec) == 0 || ec || fs::file_size(gamePackage, ec) == 0 || ec)
	{
		std::printf("SKIP custom firmware: the packages with a hashed firmware were not made\n");
		return false;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-logo-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "Cores");
	fs::create_directories(dir / "Firmware");
	fs::copy_file(hashedPackage, dir / "Cores" / "synth-hashed.chimeraCore");
	fs::copy_file(gamePackage, dir / "Cores" / "synth-game.chimeraCore");
	fs::copy_file(gamePackage, dir / "Cores" / "synth-game-again.chimeraCore");
	const std::string game = (dir / "walker.testrom").string();
	fs::copy_file(rom, game);
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (dir / "Cores").string(), error);
	installed.set("firmwareFolder", (dir / "Firmware").string(), error);
	session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
		[&installed] { return installed.firmwareFolders(); });
	NewProjectViewModel wizard(d, session, installed);
	auto text = [&](const char *rowsName, int64_t row, int32_t column) {
		std::string t;
		for (const auto &r : wizard.rowLists())
			if (r.name == rowsName) fromValue(r.model->cell(row, column), t);
		return t;
	};
	const std::string original = "CE31CFD83A86A850B5B110A3AC05B634F186C1F1";
	const fs::path mine = dir / "mylogo.bin", theirs = dir / "logo.bin";
	std::ofstream(mine, std::ios::binary) << "a logo of my own";
	std::ofstream(theirs, std::ios::binary) << "the original logo";
	char sha[41];
	uint64_t len = 0;
	CHECK(ce_sha1_file(mine.string().c_str(), sha, &len) == 1);
	const std::string mySha = sha;
	CHECK(ce_sha1_file(theirs.string().c_str(), sha, &len) == 1 && lower(sha) == lower(original));
	CHECK(wizard.coreNames.get() == "Synth Game\nSynth Hashed");
	/* game cores and emulators apart; two packages of one core told apart
	 * by the package's hash; the date in Chimera's clock */
	CHECK(std::regex_match(wizard.coreLines.get(), std::regex("Synth Hashed  [0-9a-f]{8}( local)?  -  Synthetic Witness")));
	CHECK(wizard.run("chooseKind", {std::string("games")}, error).has_value());
	CHECK(std::regex_match(wizard.coreLines.get(), std::regex("(Synth Game  2026-10-18 18:35 CEST  \\([0-9a-f]{8}( local)?\\)  \\[package [0-9A-F]{8}\\]  -  Synthetic Witness\n?){2}")));
	CHECK(wizard.run("chooseCoreLine", {int64_t{1}}, error).has_value() && wizard.core.get() == "Synth Game" && wizard.coreLine.get() == 1);
	/* a core chosen by name shows its kind */
	CHECK(wizard.run("chooseCore", {std::string("Synth Hashed")}, error).has_value() && wizard.kind.get() == "emulators" && wizard.coreLine.get() == 0);
	CHECK(wizard.run("chooseCore", {std::string("Synth Game")}, error).has_value() && wizard.kind.get() == "games" && wizard.coreLine.get() >= 0);
	CHECK(wizard.systems.get() == "Synthetic Witness");

	/* not a game: only the file the package names */
	CHECK(wizard.run("chooseCore", {std::string("Synth Hashed")}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value() && !wizard.ready.get());
	CHECK(!wizard.run("chooseFirmware", {std::string("logo"), mine.string()}, error) &&
		error == "mylogo.bin is not this file: its hash is " + mySha + ", the requirement is " + original);
	CHECK(!wizard.ready.get());
	CHECK(wizard.run("chooseFirmware", {std::string("logo"), theirs.string()}, error).has_value());
	CHECK(wizard.ready.get() && text("firmware", 0, 3) == "chosen" && wizard.status.get().empty());

	/* a game: a file of the person's own, its hash pinned */
	CHECK(wizard.run("chooseCore", {std::string("Synth Game")}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value() && !wizard.ready.get());
	CHECK(wizard.run("chooseFirmware", {std::string("logo"), mine.string()}, error).has_value());
	CHECK(wizard.status.get() == "mylogo.bin is a file of your own, not the original logo: the project pins its hash (" + mySha + ")");
	CHECK(wizard.ready.get() && text("firmware", 0, 2) == mine.string() && text("firmware", 0, 3) == "your own");
	const fs::path made = dir / "mylogo.chimeraProject";
	CHECK(wizard.run("create", {made.string()}, error).has_value());
	CHECK(d.until([&] { return session.isOpen.get() && session.projectPath.get() == made.string(); }, 60));
	{
		const std::string project = projectText(made);
		CHECK(project.find(mySha) != std::string::npos || project.find(lower(mySha)) != std::string::npos);
		CHECK(project.find(original) == std::string::npos && project.find(lower(original)) == std::string::npos);
	}
	/* Config > Firmware: each installed core's declared firmware, and what is on hand */
	{
		FirmwareViewModel survey(d, installed);
		std::string e;
		CHECK(survey.run("refresh", {}, e).has_value());
		RowModel &lines = *survey.rowLists()[0].model;
		auto lineOfCore = [&](const std::string &core) {
			for (int64_t r = 0; r < lines.rowCount(); r++)
			{
				std::string c, kind;
				fromValue(lines.cell(r, 0), c);
				fromValue(lines.cell(r, 2), kind);
				if (c == core && kind == "row") return r;
			}
			return int64_t{-1};
		};
		auto logoItem = [&]() -> const FirmwareViewModel::Row * {
			for (const auto &r : survey.items())
				if (r.core == "Synth Hashed" && r.id == "logo") return &r;
			return nullptr;
		};
		const int64_t logoLine = lineOfCore("Synth Hashed");
		CHECK(logoLine >= 0 && logoItem() != nullptr);
		if (logoLine >= 0 && logoItem() != nullptr)
		{
			/* the game core's file of the person's own: on hand, a dump the core has never seen */
			bool gameLogo = false;
			for (const auto &r : survey.items())
				gameLogo = gameLogo || (r.core == "Synth Game" && r.state == FirmwareViewModel::Unrecognised && r.path == mine.string());
			CHECK(gameLogo);
			/* the emulator's: a file whose hash is another is not a dump it knows; the original is; gone is said */
			CHECK(survey.run("setFile", {logoLine, mine.string()}, e).has_value() && logoItem()->state == FirmwareViewModel::Unrecognised);
			CHECK(survey.status.get() == "mylogo.bin: right size, a dump the core has never seen - used anyway");
			CHECK(survey.run("setFile", {logoLine, theirs.string()}, e).has_value() && logoItem()->state == FirmwareViewModel::Good);
			const fs::path moved = dir / "moved.bin";
			fs::copy_file(theirs, moved);
			CHECK(survey.run("setFile", {logoLine, moved.string()}, e).has_value());
			fs::remove(moved);
			CHECK(survey.run("refresh", {}, e).has_value() && logoItem()->state == FirmwareViewModel::Unreadable);
			/* cleared: looked for in the firmware folder, where it is not */
			CHECK(survey.run("clearFile", {logoLine}, e).has_value() && logoItem()->state == FirmwareViewModel::Missing && survey.missing.get() >= 1);
			/* a folder scanned: the original found by its hash, under any name, for every core that declares it */
			fs::create_directories(dir / "dumps" / "deep");
			fs::copy_file(theirs, dir / "dumps" / "deep" / "renamed.rom");
			CHECK(survey.run("scanFolder", {(dir / "dumps").string(), false}, e) == Value(int64_t{0}));
			CHECK(survey.run("scanFolder", {(dir / "dumps").string(), true}, e) == Value(int64_t{2}));
			CHECK(logoItem()->state == FirmwareViewModel::Good && logoItem()->path == (dir / "dumps" / "deep" / "renamed.rom").string());
			CHECK(!survey.run("setFile", {int64_t{99}, theirs.string()}, e) && e == "no line 99");
			/* put back as the test had it: nothing chosen for the emulator, nor the original for the game */
			installed.rememberFirmware("Synth Hashed", "logo", "");
			installed.rememberFirmware("Synth Hashed", "logo#" + original, "");
			installed.rememberFirmware("Synth Game", "logo#" + original, "");
		}
	}
	/* where it was chosen is remembered: that is how the project found it */
	CHECK(installed.chosenFirmware.get().find("\"Synth Game\"") != std::string::npos &&
		installed.chosenFirmware.get().find("mylogo.bin") != std::string::npos);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* firmware not found at an open is asked for in Locate Project Files,
	 * as the project's files are (issue 397): a file of another hash is
	 * refused, the right one is taken and remembered for the core; a folder
	 * scanned finds it too */
	session.setFirmwareKeeper([&installed](const std::string &core, const std::string &id, const std::string &path) {
		installed.rememberFirmware(core, id, path);
	});
	const fs::path away = dir / "elsewhere" / "given.bin";
	fs::create_directories(away.parent_path());
	fs::rename(mine, away);
	installed.rememberFirmware("Synth Game", "logo", "");
	{
		RowModel *files = nullptr;
		for (const auto &r : session.rowLists())
			if (r.name == "projectFiles") files = r.model;
		CHECK(files != nullptr);
		if (files == nullptr) return false;
		auto cell = [&](int64_t row, int32_t column) {
			std::string t;
			fromValue(files->cell(row, column), t);
			return t;
		};
		const int64_t opensBefore = session.opens.get();
		session.run("openProject", {made.string()}, error);
		CHECK(d.until([&] { return session.resolvingFiles.get() && files->rowCount() == 2; }, 60) && !session.isOpen.get());
		CHECK(session.status.get() == "The firmware this project needs was not found: locate it, or scan a folder");
		CHECK(cell(0, 3) == "found, hash matches");
		CHECK(cell(1, 1) == "firmware" && cell(1, 3) == "not found" && lower(cell(1, 4)) == lower(mySha));
		CHECK(!session.run("openWithFiles", {}, error) && error == "a file is still not found");
		CHECK(!session.run("locateProjectFile", {int64_t{1}, theirs.string()}, error) &&
			lower(error) == lower("logo.bin is not the firmware the project needs: its hash is " + original + ", the project needs " + mySha));
		CHECK(session.run("locateProjectFile", {int64_t{1}, away.string()}, error).has_value() && error.empty());
		CHECK(d.until([&] { return cell(1, 3) == "found, hash matches"; }, 20));
		CHECK(installed.chosenFirmwareFor("Synth Game", "logo") == away.string());
		CHECK(session.run("openWithFiles", {}, error).has_value());
		CHECK(d.until([&] { return session.opens.get() > opensBefore && session.isOpen.get(); }, 60));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		/* Started again with its firmware gone, the project waits for it too,
		 * and goes on with its changes not saved still marked. Saved, it
		 * goes on saved; and one opened instead of the one waiting is
		 * its own, with nothing changed */
		{
			const fs::path gone = dir / "elsewhere" / "gone.bin";
			const int64_t opensFirst = session.opens.get();
			session.run("openProject", {made.string()}, error);
			CHECK(d.until([&] { return session.opens.get() > opensFirst && session.isOpen.get(); }, 60));
			auto waits = [&] {
				fs::rename(away, gone);
				installed.rememberFirmware("Synth Game", "logo", "");
				session.run("restart", {}, error);
				const bool waiting = d.until([&] { return session.resolvingFiles.get() && files->rowCount() == 2; }, 60);
				fs::rename(gone, away);
				return waiting && !session.isOpen.get() && !session.unsaved.get();
			};
			/* located, and the window has heard so: it opens nothing before */
			auto locate = [&] {
				return session.run("locateProjectFile", {int64_t{1}, away.string()}, error).has_value() &&
					d.until([&] { return cell(1, 3) == "found, hash matches"; }, 20);
			};
			auto goesOn = [&] {
				const int64_t was = session.opens.get();
				const bool located = locate() && session.run("openWithFiles", {}, error).has_value();
				const bool opened = d.until([&] { return session.opens.get() > was && session.isOpen.get(); }, 60);
				d.until([] { return false; }, 0.2);
				return located && opened;
			};
			CHECK(waits() && goesOn() && !session.unsaved.get());
			session.markChanged();
			CHECK(waits() && goesOn() && session.unsaved.get());
			/* found, then gone again before it goes on: it waits a second time */
			CHECK(waits() && locate());
			fs::rename(away, gone);
			installed.rememberFirmware("Synth Game", "logo", "");
			CHECK(session.run("openWithFiles", {}, error).has_value());
			CHECK(d.until([&] { return session.resolvingFiles.get(); }, 60) && !session.isOpen.get());
			fs::rename(gone, away);
			CHECK(goesOn() && session.unsaved.get());
			CHECK(waits());
			const int64_t was = session.opens.get();
			session.run("openProject", {made.string()}, error);
			CHECK(goesOn());
			CHECK(d.until([&] { return session.opens.get() > was && session.isOpen.get(); }, 60) && !session.unsaved.get());
			/* ...and still has nothing changed when it is started again itself */
			const int64_t once = session.opens.get();
			session.run("restart", {}, error);
			CHECK(d.until([&] { return session.opens.get() > once && session.isOpen.get(); }, 60) && !session.unsaved.get());
			session.run("close", {}, error);
			CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
			installed.rememberFirmware("Synth Game", "logo", away.string());
		}
		/* remembered: the next open asks nothing */
		const int64_t opensThen = session.opens.get();
		session.run("openProject", {made.string()}, error);
		CHECK(d.until([&] { return session.opens.get() > opensThen && session.isOpen.get(); }, 60) && !session.resolvingFiles.get());
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		/* forgotten, and found by a folder scanned */
		installed.rememberFirmware("Synth Game", "logo", "");
		session.run("openProject", {made.string()}, error);
		CHECK(d.until([&] { return session.resolvingFiles.get() && files->rowCount() == 2; }, 60));
		CHECK(session.run("scanForProjectFiles", {(dir / "elsewhere").string(), true}, error) == Value(int64_t{1}));
		CHECK(d.until([&] { return cell(1, 3) == "found, hash matches"; }, 20));
		CHECK(session.run("cancelOpen", {}, error).has_value());
		CHECK(d.until([&] { return !session.resolvingFiles.get() && session.status.get() == "The project was not opened"; }, 20));
		installed.rememberFirmware("Synth Game", "logo", "");
	}
	/* Chimera's --firmware: a file given for this run, found nowhere else, is
	 * used where its hash is the one the project pins (review, 2026-10-26) */
	{
		const int64_t opensBefore = session.opens.get();
		session.setRunFirmware({{"logo", away.string()}});
		session.run("openProject", {made.string()}, error);
		CHECK(d.until([&] { return session.opens.get() > opensBefore && session.isOpen.get(); }, 60));
		session.setRunFirmware({});
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		fs::rename(away, mine);
	}
	/* a folder scanned finds a file by the hash the package gives, whatever
	 * it is called */
	CHECK(wizard.run("chooseCore", {std::string("Synth Hashed")}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value() && !wizard.ready.get());
	fs::create_directories(dir / "scan" / "deeper");
	fs::copy_file(theirs, dir / "scan" / "deeper" / "renamed.bin");
	std::ofstream(dir / "scan" / "logo.bin") << "a logo by the right name and another hash";
	CHECK(wizard.run("scanFolder", {(dir / "scan").string()}, error).has_value());
	CHECK(wizard.status.get() == "scanned 2 files; 1 requirement resolved" && wizard.ready.get());
	CHECK(text("firmware", 0, 2) == (dir / "scan" / "deeper" / "renamed.bin").string());
	removeTree(dir);
	return true;
}

/* A firmware that names its known dumps and takes any other file of its size
 * as the person's own ("acceptAny", user-decided 2026-12-04). New Project
 * finds a known dump by its hash and names it, refuses a file of another
 * size, and takes one of its size as the person's own, with a line that says
 * so; the project pins that file's hash and remembers it under that hash.
 * A file remembered for the core is taken the same way, the Firmware window
 * names a known dump and takes a file of the person's own, and an open that
 * locates the file takes one of its size. An entry without the key still
 * takes only its exact file. */
bool anyFirmware(const char *rom, const char *anyPackage, const char *hashedPackage)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(anyPackage, ec) == 0 || ec || fs::file_size(hashedPackage, ec) == 0 || ec)
	{
		std::printf("SKIP firmware of any dump: the packages with a hashed firmware were not made\n");
		return false;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-any-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "Cores");
	fs::create_directories(dir / "Firmware");
	fs::copy_file(anyPackage, dir / "Cores" / "synth-any.chimeraCore");
	fs::copy_file(hashedPackage, dir / "Cores" / "synth-hashed.chimeraCore");
	const std::string game = (dir / "walker.testrom").string();
	fs::copy_file(rom, game);
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (dir / "Cores").string(), error);
	installed.set("firmwareFolder", (dir / "Firmware").string(), error);
	session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
		[&installed] { return installed.firmwareFolders(); });
	session.setFirmwareKeeper([&installed](const std::string &core, const std::string &id, const std::string &path) {
		installed.rememberFirmware(core, id, path);
	});
	NewProjectViewModel wizard(d, session, installed);
	auto text = [&](int64_t row, int32_t column) {
		std::string t;
		for (const auto &r : wizard.rowLists())
			if (r.name == std::string("firmware")) fromValue(r.model->cell(row, column), t);
		return t;
	};
	auto shaOf = [](const fs::path &p) {
		char sha[41] = {};
		uint64_t len = 0;
		ce_sha1_file(p.string().c_str(), sha, &len);
		return std::string(sha);
	};
	const std::string original = "CE31CFD83A86A850B5B110A3AC05B634F186C1F1";
	const fs::path revised = dir / "Firmware" / "renamed-revised.bin", mine = dir / "mine.bin", short16 = dir / "short.bin";
	std::ofstream(revised, std::ios::binary) << "the revised logo!";
	std::ofstream(mine, std::ios::binary) << "a logo of my own!";
	std::ofstream(short16, std::ios::binary) << "a logo of my own";
	const std::string mySha = shaOf(mine);
	/* the key it is remembered under: the id and its own hash, upper case */
	std::string myKey = "logo#" + mySha;
	for (char &c : myKey) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	myKey.replace(0, 4, "logo");
	CHECK(lower(shaOf(revised)) == lower("5C7889207533BAC87AC53F27CE8CBCD6CC1FE1D3") && fs::file_size(mine) == 17 && fs::file_size(short16) == 16);

	/* a known dump in the firmware folder: found by its hash and named; the
	 * entry's own label names one dump, so it is not the line's title */
	CHECK(wizard.run("chooseCore", {std::string("Synth Any")}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value());
	CHECK(wizard.ready.get() && text(0, 2) == revised.string() && text(0, 3) == "by its hash");
	CHECK(text(0, 8) == "found: renamed-revised.bin (Revised logo)" && text(0, 5) == "The logo");
	/* another size: refused, and what was found stays */
	CHECK(!wizard.run("chooseFirmware", {std::string("logo"), short16.string()}, error) && error == "short.bin is 16 bytes, and this firmware is 17 bytes");
	CHECK(wizard.ready.get() && text(0, 2) == revised.string());
	/* its size: the person's own, said in one line, its hash pinned */
	CHECK(wizard.run("chooseFirmware", {std::string("logo"), mine.string()}, error).has_value());
	CHECK(wizard.status.get() == "mine.bin is not a dump this core knows. It is used as your own: the project pins its hash (" + mySha +
		"), and a movie made with it plays back only with this file");
	CHECK(wizard.ready.get() && text(0, 2) == mine.string() && text(0, 3) == "your own" && text(0, 8) == "your own: mine.bin");
	const fs::path made = dir / "mine.chimeraProject";
	CHECK(wizard.run("create", {made.string()}, error).has_value());
	CHECK(d.until([&] { return session.isOpen.get() && session.projectPath.get() == made.string(); }, 60));
	{
		const std::string project = projectText(made);
		CHECK(project.find(mySha) != std::string::npos || project.find(lower(mySha)) != std::string::npos);
		CHECK(project.find(original) == std::string::npos && project.find(lower(original)) == std::string::npos);
	}
	/* remembered under its own hash, and as the core's file for the id; never under the original's */
	CHECK(installed.chosenFirmwareFor("Synth Any", myKey) == mine.string() && installed.chosenFirmwareFor("Synth Any", "logo") == mine.string());
	CHECK(installed.chosenFirmwareFor("Synth Any", "logo#" + original).empty());
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));

	/* the file remembered for the core, with no known dump on hand: taken as the person's own */
	fs::rename(revised, dir / "revised.bin");
	{
		NewProjectViewModel again(d, session, installed);
		auto row = [&](int32_t column) {
			std::string t;
			for (const auto &r : again.rowLists())
				if (r.name == std::string("firmware")) fromValue(r.model->cell(0, column), t);
			return t;
		};
		CHECK(again.run("chooseCore", {std::string("Synth Any")}, error).has_value());
		CHECK(again.run("addFile", {std::string("rom"), game}, error).has_value());
		CHECK(again.ready.get() && row(2) == mine.string() && row(3) == "your own");
		/* one remembered of another size is not taken */
		installed.rememberFirmware("Synth Any", "logo", short16.string());
		CHECK(again.run("chooseCore", {std::string("Synth Hashed")}, error).has_value());
		CHECK(again.run("chooseCore", {std::string("Synth Any")}, error).has_value());
		CHECK(again.run("addFile", {std::string("rom"), game}, error).has_value());
		CHECK(!again.ready.get() && row(2).empty());
		installed.rememberFirmware("Synth Any", "logo", mine.string());
	}

	/* an entry without the key: the same file is refused, as it always was */
	CHECK(wizard.run("chooseCore", {std::string("Synth Hashed")}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), game}, error).has_value() && !wizard.ready.get());
	CHECK(!wizard.run("chooseFirmware", {std::string("logo"), mine.string()}, error) &&
		error == "mine.bin is not this file: its hash is " + mySha + ", the requirement is " + original);

	/* the Firmware window: a known dump named, the release column not the entry's label, a file of the person's own taken */
	{
		FirmwareViewModel survey(d, installed);
		std::string e;
		CHECK(survey.run("refresh", {}, e).has_value());
		RowModel &lines = *survey.rowLists()[0].model;
		int64_t line = -1;
		for (int64_t r = 0; r < lines.rowCount(); r++)
		{
			std::string c, kind;
			fromValue(lines.cell(r, 0), c);
			fromValue(lines.cell(r, 2), kind);
			if (c == "Synth Any" && kind == "row") line = r;
		}
		auto item = [&]() -> const FirmwareViewModel::Row * {
			for (const auto &r : survey.items())
				if (r.core == "Synth Any" && r.id == "logo") return &r;
			return nullptr;
		};
		CHECK(line >= 0 && item() != nullptr);
		if (line >= 0 && item() != nullptr)
		{
			CHECK(item()->state == FirmwareViewModel::Unrecognised && item()->path == mine.string());
			CHECK(survey.run("setFile", {line, (dir / "revised.bin").string()}, e).has_value() && item()->state == FirmwareViewModel::Good);
			CHECK(survey.status.get() == "revised.bin: found, hash matches: Revised logo");
			std::string release;
			fromValue(lines.cell(line, 5), release);
			CHECK(release.empty());
			CHECK(survey.run("setFile", {line, mine.string()}, e).has_value() && item()->state == FirmwareViewModel::Unrecognised &&
				item()->path == mine.string());
			CHECK(installed.chosenFirmwareFor("Synth Any", myKey) == mine.string() && installed.chosenFirmwareFor("Synth Any", "logo#" + original).empty());
			survey.picked.set(line);
			CHECK(survey.detail.get().find("expects " + original + " or another dump it knows; any other file of 17 bytes is used as your own") !=
				std::string::npos);
		}
	}

	/* an open that locates the file, for a project that pins none: one of
	 * another size refused, one of its size taken and remembered by its hash */
	{
		const char *err = nullptr;
		ce_project *p = ce_project_open(made.string().c_str(), &err);
		CHECK(p != nullptr);
		const fs::path unpinned = dir / "unpinned.chimeraProject";
		if (p != nullptr)
		{
			CHECK(ce_project_set_firmware_text(p, "[]", &err) == 0 && ce_project_save(p, unpinned.string().c_str(), &err) == 0);
			ce_project_free(p);
		}
		const fs::path away = dir / "elsewhere" / "given.bin";
		fs::create_directories(away.parent_path());
		fs::rename(mine, away);
		installed.rememberFirmware("Synth Any", "logo", "");
		installed.rememberFirmware("Synth Any", myKey, "");
		RowModel *files = nullptr;
		for (const auto &r : session.rowLists())
			if (r.name == "projectFiles") files = r.model;
		CHECK(files != nullptr);
		if (files == nullptr) return false;
		auto cell = [&](int64_t row, int32_t column) {
			std::string t;
			fromValue(files->cell(row, column), t);
			return t;
		};
		const int64_t opensBefore = session.opens.get();
		session.run("openProject", {unpinned.string()}, error);
		CHECK(d.until([&] { return session.resolvingFiles.get() && files->rowCount() == 2; }, 60) && !session.isOpen.get());
		CHECK(cell(1, 1) == "firmware" && cell(1, 4).empty());
		CHECK(!session.run("locateProjectFile", {int64_t{1}, short16.string()}, error) && error == "short.bin is 16 bytes, and this firmware is 17 bytes");
		CHECK(session.run("locateProjectFile", {int64_t{1}, away.string()}, error).has_value() && error.empty());
		/* no hash was asked of it, so it is "chosen" */
		CHECK(d.until([&] { return cell(1, 3) == "chosen"; }, 20));
		CHECK(session.run("openWithFiles", {}, error).has_value());
		CHECK(d.until([&] { return session.opens.get() > opensBefore && session.isOpen.get(); }, 60));
		CHECK(d.until([&] { return installed.chosenFirmwareFor("Synth Any", myKey) == away.string(); }, 20));
		CHECK(installed.chosenFirmwareFor("Synth Any", "logo") == away.string());
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	installed.rememberFirmware("Synth Any", "logo", "");
	installed.rememberFirmware("Synth Any", myKey, "");
	installed.rememberFirmware("Synth Any", "logo#" + original, "");
	removeTree(dir);
	return true;
}

/* A core's own tools (Tools > Core-Specific Tools): every installed core's,
 * with nothing open; the form drawn from its package, what is missing said
 * in the tool's words, several files in their order, an option, the file
 * written where it was suggested, and a refusal by the core said as the
 * failure, leaving the file that was there */
bool coreTools(const char *slotsPackage, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(slotsPackage, ec) == 0 || ec)
	{
		std::printf("SKIP core tools: no slots package\n");
		return false;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-tool-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	auto write = [&](const char *name, const std::string &bytes) {
		std::ofstream out(dir / name, std::ios::binary);
		out << bytes;
	};
	(void)rom;
	write("a.part", "abc");
	write("b.part", "de");
	write("empty.part", "");
	fs::create_directories(dir / "Cores");
	ManualDispatcher d;
	CoresViewModel installed(d);
	std::string error;
	/* no core with tools: none offered */
	installed.set("coresFolder", (dir / "Cores").string(), error);
	CHECK(installed.coreTools.get() == "[]");
	fs::copy_file(slotsPackage, dir / "Cores" / "synth-slots.chimeraCore");
	installed.run("refresh", {}, error);
	CHECK(installed.coreTools.get().find("\"core\": \"Synth Slots\"") != std::string::npos
		&& installed.coreTools.get().find("\"menu\": \"Join Synth Parts...\"") != std::string::npos);
	CoreToolViewModel tool(d, installed);
	CHECK(!tool.run("open", {std::string("Synth Slots"), std::string("nothing")}, error).has_value() || !error.empty());
	CHECK(error == "Synth Slots has no tool nothing.");
	CHECK(tool.run("open", {std::string("Synth Slots"), std::string("join")}, error).has_value());
	CHECK(tool.title.get() == "Synth Slots: Join Synth Parts" && tool.description.get() == "Joins the parts into one file, in the order they are listed.");
	RowModel *in = nullptr, *out = nullptr, *opts = nullptr;
	for (const auto &r : tool.rowLists())
	{
		if (r.name == "inputs") in = r.model;
		if (r.name == "outputs") out = r.model;
		if (r.name == "options") opts = r.model;
	}
	CHECK(in != nullptr && out != nullptr && opts != nullptr && in->rowCount() == 1 && out->rowCount() == 1 && opts->rowCount() == 1);
	std::string t;
	bool many = false;
	fromValue(in->cell(0, 2), t);
	CHECK(t == "*.part");
	fromValue(in->cell(0, 4), many);
	CHECK(many);
	/* what is missing, in the tool's words */
	CHECK(!tool.run("run", {}, error).has_value() || !error.empty());
	CHECK(error == "Choose the Parts." && tool.failure.get() == error);
	CHECK(tool.run("addFile", {std::string("part"), (dir / "a.part").string()}, error).has_value());
	CHECK(tool.run("addFile", {std::string("part"), (dir / "b.part").string()}, error).has_value());
	fromValue(in->cell(0, 5), t);
	CHECK(t == "a.part\nb.part");
	/* the file it writes, suggested beside the first part and named after it */
	fromValue(out->cell(0, 3), t);
	CHECK(t == (dir / "a.bin").string());
	CHECK(tool.run("setOption", {std::string("backwards"), true}, error).has_value());
	CHECK(tool.run("run", {}, error).has_value());
	CHECK(d.until([&] { return tool.runs.get() == 1; }, 60));
	CHECK(tool.result.get() == "joined 2 parts, 5 bytes" && tool.failure.get().empty() && !tool.running.get());
	CHECK(readFile(dir / "a.bin") == "cbaed");
	/* the order picked is the order read */
	CHECK(tool.run("moveFile", {std::string("part"), int64_t{1}, int64_t{0}}, error).has_value());
	CHECK(tool.run("setOption", {std::string("backwards"), false}, error).has_value());
	CHECK(tool.run("setOutput", {std::string("joined"), (dir / "other.bin").string()}, error).has_value());
	CHECK(tool.run("run", {}, error).has_value());
	CHECK(d.until([&] { return tool.runs.get() == 2; }, 60));
	CHECK(readFile(dir / "other.bin") == "deabc");
	/* refused by the core: said as the failure, by the file's own name */
	CHECK(tool.run("addFile", {std::string("part"), (dir / "empty.part").string()}, error).has_value());
	CHECK(tool.run("run", {}, error).has_value());
	CHECK(d.until([&] { return tool.runs.get() == 3; }, 60));
	CHECK(tool.failure.get() == "the part empty.part is empty" && tool.result.get().empty());
	/* and the file it was to write is as it was: nothing half-written over it */
	CHECK(readFile(dir / "other.bin") == "deabc" && !fs::exists(dir / "other.bin.part"));
	/* what the tool does not declare */
	CHECK(!tool.run("setOutput", {std::string("nowhere"), (dir / "x").string()}, error).has_value() || !error.empty());
	CHECK(error == "This tool writes no file nowhere.");
	removeTree(dir);
	return true;
}

/* The cores that take a kind of file (New Project's start from a dropped
 * file asks it); a game is never opened by itself, only in a project (owner,
 * 2026-10-26) */
bool openByKind(const char *package, const char *rom, const char *again)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(again, ec) == 0 || ec)
	{
		std::printf("SKIP choosing between cores: no second package was made\n");
		return false;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-kind-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	const fs::path cores = dir / "Cores";
	fs::create_directories(cores);
	fs::copy_file(package, cores / "synth-box.chimeraCore");
	/* the case of the name does not matter */
	const std::string game = (dir / "Walker.TestRom").string();
	fs::copy_file(rom, game);
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", cores.string(), error);
	const auto takes = installed.coresFor("testrom");
	CHECK(takes.size() == 1 && takes[0].first == "Synth" && installed.coresFor("md").empty());
	CHECK(installed.rowLists()[0].model->columnName(3) == "takes");
	std::string column;
	fromValue(installed.rowLists()[0].model->cell(0, 3), column);
	CHECK(column == ".testrom");
	/* two do: both are listed, the first for New Project's start */
	fs::copy_file(again, cores / "synth-again.chimeraCore");
	installed.run("refresh", {}, error);
	const auto both = installed.coresFor("testrom");
	CHECK(both.size() == 2 && both[0].first == "Synth" && both[1].first == "Synth Again");
	/* and the session has nothing that opens a game alone */
	for (const char *gone : {"open", "openGame", "chooseCore", "saveAsProject"})
	{
		error.clear();
		CHECK(!session.run(gone, {game}, error) && error == std::string("session has no command ") + gone);
	}
	CHECK(!session.isOpen.get());
	removeTree(dir);
	return true;
}

} // namespace

/* A crash note, as the crash module writes one (docs/project.md, "Crash
 * notes"): what failed, where and in whose code; the note of the process
 * that left recovered work, not an earlier one given the same id; only the
 * newest kept, their dumps with them. Arming is Windows' alone. */
void crashNotes()
{
	namespace fs = std::filesystem;
	const std::string driverFastFail = "Chimera crash note\n"
		"time=2026-09-13 13:38:03\n"
		"process=4242\n"
		"code=0xc0000409\n"
		"kind=fast fail (the process ended itself; no handler runs)\n"
		"fastfail=7 FATAL_APP_EXIT\n"
		"address=0x7ffb1108eb9d\n"
		"module=nvoglv64.dll\n"
		"offset=0x108eb9d\n"
		"fatal=1\n"
		"frame=21\n"
		"\n"
		"session:\n"
		"  project=C:\\TAS\\nss102.chimeraProject\n"
		"  system=Flash\n"
		"\n"
		"stack (faulting thread):\n"
		"  #00 nvoglv64.dll+0x108eb9d\n"
		"  #01 KERNEL32.DLL+0x1259d  BaseThreadInitThunk+0x1d\n"
		"\n"
		"dump=written\n";
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-crash-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	auto write = [&](const std::string &stem, const std::string &text, bool dump) {
		const fs::path note = dir / (stem + ".txt");
		std::ofstream(note, std::ios::binary) << text;
		if (dump) std::ofstream(dir / (stem + ".dmp"), std::ios::binary) << "MDMP";
		return note.string();
	};
	const std::string path = write("2026-09-13 13.38.03 pid4242", driverFastFail, true);
	crash::Note note;
	CHECK(crash::parse(driverFastFail, path, note));
	CHECK(note.processId == 4242 && note.time == "2026-09-13 13:38:03");
	CHECK(note.summary() == "fast fail in nvoglv64.dll+0x108eb9d (the NVIDIA graphics driver) at frame 21");
	CHECK(note.session.find("project=C:\\TAS\\nss102.chimeraProject") != std::string::npos);
	CHECK(note.stack.rfind("#00 nvoglv64.dll+0x108eb9d", 0) == 0);
	/* a field after the stack is still a field */
	CHECK(note.field("dump") == "written" && note.dump == (dir / "2026-09-13 13.38.03 pid4242.dmp").string());
	/* no frame, a module nobody is named for, CR LF, no dump */
	CHECK(crash::parse("Chimera crash note\r\nprocess=7\r\ncode=0xc0000005\r\nkind=access violation\r\nmodule=chimera.dll\r\noffset=0x10\r\nframe=0\r\n",
			  "x.txt", note) &&
		note.summary() == "access violation in chimera.dll+0x10" && note.time.empty() && note.dump.empty());
	CHECK(!crash::parse("time=2026-09-13 13:38:03\nprocess=1\n", "x.txt", note) && !crash::parse("", "x.txt", note));
	/* the process's own note, not one an earlier process with the same id left */
	CHECK(crash::noteFor(4242, "2026-09-13 13:30:00", dir.string()).has_value());
	CHECK(!crash::noteFor(4242, "2026-09-13 13:40:00", dir.string()).has_value());
	CHECK(!crash::noteFor(4243, "2026-09-13 13:30:00", dir.string()).has_value());
	CHECK(!crash::noteFor(4242, "2026-09-13 13:30:00", (dir / "none").string()).has_value());
	CHECK(!crash::noteFor(4242, "", dir.string()).has_value());
	/* the newest kept, their dumps with them; what is not a note left alone */
	for (int day = 10; day <= 14; day++)
		write("2026-09-" + std::to_string(day) + " 12.00.00 pid" + std::to_string(day), driverFastFail, true);
	std::ofstream(dir / "readme.md") << "not a note";
	CHECK(crash::notesIn(dir.string()).size() == 6 && crash::notesIn(dir.string()).front().path == (dir / "2026-09-14 12.00.00 pid14.txt").string());
	crash::prune(dir.string(), 2);
	std::vector<std::string> left;
	for (const auto &e : fs::directory_iterator(dir)) left.push_back(e.path().filename().string());
	std::sort(left.begin(), left.end());
	CHECK((left == std::vector<std::string>{"2026-09-13 13.38.03 pid4242.dmp", "2026-09-13 13.38.03 pid4242.txt",
		"2026-09-14 12.00.00 pid14.dmp", "2026-09-14 12.00.00 pid14.txt", "readme.md"}));
	CHECK(crash::whoseModule("atio6axx.dll").empty() && crash::whoseModule("amdxx64.dll") == "the AMD graphics driver" &&
		crash::whoseModule("ig9icd64.dll") == "the Intel graphics driver" && crash::whoseModule("opengl32.dll") == "the graphics system");
#ifndef _WIN32
	/* arming is Windows' alone: elsewhere it says why, and the rest does nothing */
	CHECK(crash::arm(dir.string(), dir.string()) == "crash notes are written by Windows Error Reporting" && !crash::armed());
	crash::noteFrame(5);
	crash::describeSession("no project open");
#endif
	removeTree(dir);
}

/* Chimera's clock for a core's date (chimera issue 331) */
void europeanClock()
{
	auto at = [](const char *iso) {
		int64_t t = 0;
		return parseIsoTime(iso, t) ? europeanTime(t) : std::string("unread");
	};
	CHECK(at("2026-10-18T16:35:00Z") == "2026-10-18 18:35 CEST");
	CHECK(at("2026-01-15T12:00:00Z") == "2026-01-15 13:00 CET");
	CHECK(at("2026-03-29T00:59:00Z") == "2026-03-29 01:59 CET" && at("2026-03-29T01:00:00Z") == "2026-03-29 03:00 CEST");
	CHECK(at("2026-10-25T00:59:00Z") == "2026-10-25 02:59 CEST" && at("2026-10-25T01:00:00Z") == "2026-10-25 02:00 CET");
	CHECK(at("2026-11-30T23:30:00Z") == "2026-12-01 00:30 CET");
	CHECK(at("2026-10-18T12:35:00-04:00") == "2026-10-18 18:35 CEST" && at("2026-10-18 16:35") == "2026-10-18 18:35 CEST");
	CHECK(at("2026-10-18T16:35:00.123Z") == "2026-10-18 18:35 CEST" && at("yesterday") == "unread" && at("2026-13-01T00:00Z") == "unread");
}

/* Chimera's throttles: the clock keeps the machine to its rate; with none
 * it goes as fast as it can; the vsync throttle moves it a frame for each
 * picture the window shows, and not at all without them */
bool throttles(const char *package, const char *rom)
{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	CHECK(session.throttle.get() == "clock");
	session.run("play", {}, error);
	auto ranIn = [&](double seconds) {
		const int64_t was = session.frame.get();
		d.until([] { return false; }, seconds);
		return session.frame.get() - was;
	};
	const int64_t clock = ranIn(0.5);
	session.throttle.set("");
	CHECK(session.status.get() == "Throttled:(none)");
	const int64_t none = ranIn(0.5);
	std::printf("throttles: %lld frames in half a second by the clock, %lld with none\n",
		static_cast<long long>(clock), static_cast<long long>(none));
	CHECK(clock >= 20 && clock <= 40 && none > clock * 3);
	session.throttle.set("vsync");
	ranIn(0.1);
	CHECK(ranIn(0.3) <= 1);
	const int64_t was = session.frame.get();
	for (int i = 0; i < 10; i++)
	{
		session.vsyncTick();
		d.until([] { return false; }, 0.03);
	}
	d.until([&] { return session.frame.get() - was >= 10; }, 2);
	CHECK(session.frame.get() - was >= 9 && session.frame.get() - was <= 11);
	/* the audio throttle: the sound as it is heard, whatever speed the clock was asked for
	 * (OpenAL's device that plays to nowhere still plays in time) */
	session.speedPercent.set(400);
	session.throttle.set("audio");
	ranIn(0.3);
	const int64_t heard = ranIn(0.5);
	session.throttle.set("clock");
	ranIn(0.1);
	const int64_t fast = ranIn(0.5);
	session.speedPercent.set(100);
	std::printf("throttles at 400%%: %lld frames in half a second by the sound, %lld by the clock\n",
		static_cast<long long>(heard), static_cast<long long>(fast));
	CHECK(heard >= 20 && heard <= 40 && fast > heard * 2);
	/* nothing else: a throttle by any other name is the clock */
	session.throttle.set("sometimes");
	CHECK(session.throttle.get() == "clock");
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return true;
}

/* Lua's tastudio library on a project: queued edits applied together,
 * markers by text and the run's own among them, a branch's text and input,
 * the lag log, and what is not here said so */
/* The Lua functions Chimera has that the window lacked: bizstring
 * (UTF-16 positions, encodings by their usual names), bit's 64-bit
 * swap, the lag counter and flag set, the movie's header, comments,
 * subtitles, lines and rerecord counting, the game's database status, and
 * the client's window and tool calls */
bool luaParity(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-lua-parity-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	/* edits before the current frame run the machine back to where it was */
	session.autoRestore.set(true);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	DisplayViewModel display(d);
	ToolWindowsViewModel tools(d);
	GuiOverlayViewModel overlay(d);
	FormsViewModel forms(d);
	PathsViewModel paths(d);
	RegistersViewModel debugger(d, session);
	MessagesViewModel messages(d);
	paths.programFolder.set(dir.string());
	LuaBridge lua;
	/* scripts run on the machine's thread, as the window has them: the show-future
	 * turn below asks Lua from there, and with scripts run here as well two threads
	 * were in the one Lua state at once (a crash on macOS, a race everywhere) */
	lua.toScripts = [&session](const std::function<void()> &job) { return session.onMachineThreadWait(job); };
	LuaConsoleViewModel console(d, lua);
	for (ViewModel *vm : std::initializer_list<ViewModel *>{&session, &roll, &display, &tools, &overlay, &forms, &paths, &debugger,
			 &console, &messages})
		lua.add(*vm);
	std::string shot = "(none)";
	tools.screenshot = [&shot](const std::string &path) { shot = path; };
	tools.windowPosition = [] { return std::pair<int64_t, int64_t>{-7, 42}; };
	int resized = 0;
	tools.resizeWindow = [&resized] { resized++; };
	std::string askedName = "(none)", askedFolder;
	std::vector<std::string> askedFilters;
	forms.openFile = [&](const std::string &name, const std::string &folder, const std::vector<std::string> &filters) {
		askedName = name;
		askedFolder = folder;
		askedFilters = filters;
		return std::string("picked.lua");
	};
	/* forms.openfile: a script's filter text as the dialog's filters */
	CHECK((FormsViewModel::nameFilters("Images (*.bmp;*.png)|*.bmp;*.png|All Files (*.*)|*.*") ==
		std::vector<std::string>{"Images (*.bmp *.png)", "All Files (*)"}));
	CHECK((FormsViewModel::nameFilters("Lua scripts|*.lua") == std::vector<std::string>{"Lua scripts (*.lua)"}));
	CHECK((FormsViewModel::nameFilters("") == std::vector<std::string>{"All Files (*)"}));
	std::string results, error;
	auto lua1 = [&](const std::string &code) {
		results.clear();
		if (!console.runForAgent(code, results, error)) return "error: " + error;
		return results;
	};
	/* forms.openfile's defaults, as Chimera's: the Lua folder, every file;
	 * the folder of the file named; and what was picked comes back */
	CHECK(lua1("forms.openfile()") == "[\"picked.lua\"]");
	CHECK(askedName.empty() && askedFolder == paths.resolve("Lua") && !askedFolder.empty());
	CHECK((askedFilters == std::vector<std::string>{"All Files (*)"}));
	lua1("forms.openfile('/some/where/a.lua', nil, 'Lua|*.lua')");
	CHECK(askedName == "/some/where/a.lua" && askedFolder == "/some/where");
	CHECK((askedFilters == std::vector<std::string>{"Lua (*.lua)"}));
	lua1("forms.openfile('a.lua', '/there')");
	CHECK(askedName == "a.lua" && askedFolder == "/there");
	lua1("forms.openfile('a.lua')");
	CHECK(askedFolder.empty());
	forms.openFile = nullptr;
	CHECK(lua1("forms.openfile()") == "[\"\"]");
	/* bizstring, before any machine */
	CHECK(lua1("bizstring.hex(10), bizstring.hex(255), bizstring.hex(-1)") == "[\"0A\", \"FF\", \"FFFFFFFFFFFFFFFF\"]");
	CHECK(lua1("bizstring.binary(5), bizstring.binary(0), bizstring.octal(8), bizstring.octal(7)") == "[\"101\", \"\", \"10\", \"07\"]");
	CHECK(lua1("bizstring.pad_start('7', 3, '0'), bizstring.pad_end('ab', 4, ''), bizstring.trim('  x y \\t'), bizstring.trim('')") ==
		"[\"007\", \"ab  \", \"x y\", null]");
	CHECK(lua1("bizstring.replace('a.b.c', '.', '-'), bizstring.toupper('abc\u{e9}'), bizstring.tolower('\u{c0}B')") ==
		"[\"a-b-c\", \"ABC\u00C9\", \"\u00E0b\"]" || lua1("bizstring.toupper('abc\u{e9}')") == "[\"ABC\xC3\x89\"]");
	/* positions in UTF-16 units: こんにちは is five */
	CHECK(lua1("bizstring.substring('\u{3053}\u{3093}\u{306B}\u{3061}\u{306F}', 1, 2), bizstring.remove('hello', 1, 3)") ==
		"[\"\xE3\x82\x93\xE3\x81\xAB\", \"ho\"]");
	CHECK(lua1("bizstring.contains('hello', 'ell'), bizstring.startswith('hello', 'he'), bizstring.endswith('hello', 'lo'), bizstring.endswith('', '')") ==
		"[true, true, true, false]");
	CHECK(lua1("bizstring.split('a,,b,c', ','), bizstring.split('a b', '  '), bizstring.fold('abcdefg', 3, '|')") ==
		"[[\"a\", \"b\", \"c\"], [\"a b\"], \"abc|def|g\"]");
	CHECK(lua1("bizstring.encode('\u{e9}'), bizstring.encode('A', 'utf-16'), bizstring.encode('\u{3042}', 'shift_jis')") == "[[195, 169], [65, 0], [130, 160]]");
	CHECK(lua1("bizstring.decode({0x82, 0xA0}, 'shift_jis') == '\u{3042}', bizstring.decode({104, 105})") == "[true, \"hi\"]");
	CHECK(lua1("bizstring.substring('abc', 2, 5)").rfind("error: ", 0) == 0);
	CHECK(lua1("bizstring.encode('x', 'no-such-encoding')").find("not a supported encoding") != std::string::npos);
	CHECK(lua1("bit.byteswap_64(0x0102030405060708) == 0x0807060504030201") == "[true]");
	/* code ending in a bracket (the closing brackets around it once closed early) */
	CHECK(lua1("({5, 6})[2]") == "[6]");
	/* the client's: the engine's name, the functions, the window */
	CHECK(lua1("client.get_lua_engine(), client.gettargetscanlineintensity()") == "[\"Lua\", 0]");
	CHECK(lua1("string.find(client.getluafunctionslist(), '\\ngetluafunctionslist\\n') ~= nil") == "[true]");
	CHECK(lua1("client.xpos(), client.ypos()") == "[-7, 42]");
	/* the tools the machine open can use, open or not, as Chimera's: with
	 * nothing open, those that need no machine; gettool opens one and gives
	 * its object, any case, and nil for a tool that cannot be used now or a
	 * name that is no tool */
	CHECK(lua1("client.getavailabletools()[0], client.getavailabletools()[1], client.getavailabletools()[2]") == "[\"luaconsole\", \"logwindow\", null]");
	CHECK(lua1("client.gettool('RamWatch') == nil, client.gettool('nosuchtool') == nil, client.gettool('LuaConsole') == chimera.luaConsole") == "[true, true, true]");
	CHECK(tools.showAsked.get() == "lua");
	CHECK(lua1("type(client.gettool('logwindow'))") == "[\"table\"]" && tools.showAsked.get() == "logWindow");
	/* client.getconfig: Chimera's names, read from the window's settings as
	 * they are when read; a choice by its name, a colour as Chimera's number;
	 * the places over the picture; read-only; nil for what is not here */
	session.speedPercent.set(100);
	session.throttle.set("clock");
	CHECK(lua1("local c = client.getconfig() return c.SpeedPercent, c.ClockThrottle, c.VSyncThrottle, c.DispManagerAR, c.MessagesColor, c.AlertMessageColor") ==
		"[100, true, false, \"System\", -1, -65536]");
	CHECK(lua1("cfg = client.getconfig()") == "[]");
	session.speedPercent.set(150);
	session.throttle.set("vsync");
	display.aspectMode.set(3);
	CHECK(lua1("cfg.SpeedPercent, cfg.ClockThrottle, cfg.VSyncThrottle, cfg.DispManagerAR, cfg.Movies.GreenzoneBudgetMb") == "[150, false, true, \"CustomRatio\", 4096]");
	messages.positions.set("{\"Fps\": {\"x\": 5, \"y\": 7, \"anchor\": 3}}");
	CHECK(lua1("cfg.Fps.X, cfg.Fps.Y, cfg.Fps.Anchor") == "[5, 7, \"BottomRight\"]");
	display.integerScale.set(true);
	CHECK(lua1("cfg.DispFixScaleInteger, cfg.DispFullscreenHacks, cfg.JmdCompression == nil, cfg.Theme == nil") == "[true, false, true, true]");
	CHECK(lua1("cfg.SpeedPercent = 5").find("SpeedPercent can be read here, not changed") != std::string::npos && session.speedPercent.get() == 150);
	CHECK(lua1("local n = 0 for k, v in pairs(cfg) do if k == 'SpeedPercent' and v == 150 then n = n + 1 end end return n") == "[1]");
	CHECK(lua1("client.createinstance == nil") == "[true]");
	session.speedPercent.set(100);
	session.throttle.set("clock");
	display.aspectMode.set(1);
	display.integerScale.set(false);
	CHECK(lua1("client.screenshot('x.png') client.screenshot()") == "[]" && shot.empty());
	CHECK(lua1("client.bufferwidth(), client.bufferheight()") == "[256, 192]");
	/* gui's two surfaces, as Chimera's: named last, else use_surface's; cleared one at a time */
	{
		auto count = [](const std::string &text, const std::string &what) {
			size_t n = 0;
			for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) n++;
			return n;
		};
		CHECK(lua1("gui.drawBox(1, 2, 3, 4, nil, nil, 'client') gui.use_surface('native') gui.drawPixel(5, 6) "
			"gui.use_surface('emu') gui.drawLine(0, 0, 1, 1)") == "[]");
		CHECK(count(overlay.shapes.get(), "\"surface\":\"client\"") == 2 && count(overlay.shapes.get(), "\"k\":\"line\"") == 1);
		CHECK(lua1("gui.clearGraphics('client')") == "[]");
		CHECK(count(overlay.shapes.get(), "client") == 0 && count(overlay.shapes.get(), "\"k\":\"line\"") == 1);
		CHECK(lua1("gui.drawPixel(1, 1, nil, 'screen')").find("screen is not the name of a display surface") != std::string::npos);
		CHECK(lua1("gui.DrawNew('client') gui.drawPixel(7, 7) gui.DrawNew('emucore', false) gui.drawPixel(8, 8)") == "[]");
		CHECK(count(overlay.shapes.get(), "\"surface\":\"client\"") == 1 && count(overlay.shapes.get(), "\"k\":\"line\"") == 1);
		console.takeOutputForAgent();
		CHECK(lua1("gui.use_surface()") == "[]" && console.takeOutputForAgent().find("Surface name cannot be nil") != std::string::npos);
		CHECK(lua1("gui.clearGraphics() gui.clearGraphics('client')") == "[]" && overlay.shapes.get() == "[]");
	}
	/* gui.createcanvas: a form of its own, "LuaCanvas", with one picture box the size asked for */
	CHECK(lua1("canvas = gui.createcanvas(120, 60) canvas.Clear(0xFF102030) canvas.DrawText(5, 6, 'hi', nil, nil, 10, 'Arial', 'bold', 'center', 'bottom') "
		"canvas.Refresh() return canvas.GetMouseX(), canvas.GetMouseY()") == "[0, 0]");
	{
		RowModel &formRows = *forms.rowLists()[0].model;
		RowModel &controls = *forms.rowLists()[1].model;
		std::string title, kind, shapes;
		int64_t w = 0, h = 0;
		fromValue(formRows.cell(formRows.rowCount() - 1, 3), title);
		fromValue(controls.cell(controls.rowCount() - 1, 2), kind);
		fromValue(controls.cell(controls.rowCount() - 1, 6), w);
		fromValue(controls.cell(controls.rowCount() - 1, 7), h);
		fromValue(controls.cell(controls.rowCount() - 1, 15), shapes);
		CHECK(title == "LuaCanvas" && kind == "picturebox" && w == 120 && h == 60);
		/* its text as Chimera's picture box writes it: black, on the half-black box, the font and alignment named */
		CHECK(shapes.find("\"text\":\"hi\"") != std::string::npos && shapes.find("\"color\":\"#FF000000\"") != std::string::npos &&
			shapes.find("\"back\":\"#80000000\"") != std::string::npos && shapes.find("\"family\":\"Arial\"") != std::string::npos &&
			shapes.find("\"halign\":\"center\"") != std::string::npos && shapes.find("outline") == std::string::npos);
		CHECK(lua1("canvas.SetTitle('Mine') canvas.save_image_to_disk('canvas.png')") == "[]");
		std::string saveTo;
		fromValue(formRows.cell(formRows.rowCount() - 1, 3), title);
		fromValue(controls.cell(controls.rowCount() - 1, 19), saveTo);
		/* on Windows the folder comes with backslashes and the name is put after a slash */
		std::replace(saveTo.begin(), saveTo.end(), '\\', '/');
		CHECK(title == "Mine" && saveTo.size() > 11 && saveTo.substr(saveTo.size() - 11) == "/canvas.png" && saveTo.find("/output/") != std::string::npos && saveTo.find("Screenshots") == std::string::npos);
	}
	/* a game open */
	/* the package is named as a published one is: <id>-<version>-<architecture> */
	const std::string published = (dir / "synth-abc123-x86_64.chimeraCore").string();
	std::filesystem::copy_file(package, published, std::filesystem::copy_options::overwrite_existing);
	openGame(session, published, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	session.run("setLag", {int64_t{0}, int64_t{0}}, error);
	/* a canvas picture goes under output/<core id> (issue 655) */
	{
		const std::string stem = "synth";
		/* the id comes from the core's name ("Synth"), not its package's file name, which a published package gives
		 * with a version and an architecture */
		CHECK(session.coreId.get() == "synth");
		std::string saveTo;
		RowModel &controls = *forms.rowLists()[1].model;
		CHECK(lua1("canvas.save_image_to_disk('id.png')") == "[]");
		fromValue(controls.cell(controls.rowCount() - 1, 19), saveTo);
		/* the same file, whichever separators the path was written with */
		CHECK(std::filesystem::path(saveTo).lexically_normal() == (dir / "output" / stem / "id.png").lexically_normal());
	}
	CHECK(lua1("gameinfo.getstatus(), gameinfo.isstatusbad()") == "[\"NotInDatabase\", false]");
	/* what the game calls its controls, beside their declared names (the roll's title tooltip) */
	{
		std::string labels;
		CHECK(fromValue(session.run("controlLabels", {}, error).value_or(Value()), labels) && labels == "P1 A\tJump\n");
	}
	/* a machine open: the tools that need one (a core's own tools are its
	 * windows, not Chimera's: no trace logger, debugger or surface viewer, issue 610) */
	{
		const std::string expected = "tastudio luaconsole ramwatch ramsearch hexeditor macroinputtool logwindow ";
		CHECK(lua1("local t, out = client.getavailabletools(), '' for i = 0, #t do out = out .. t[i] .. ' ' end return out") == "[\"" + expected + "\"]");
		CHECK(lua1("client.gettool('TAStudio') == chimera.pianoRoll") == "[true]" && tools.showAsked.get() == "tastudio");
	}
	/* the game as Chimera names and hashes it */
	{
		char hex[41] = {};
		ce_sha1_file((dir / "walker.testrom").string().c_str(), hex, nullptr);
		const std::string named = lua1("gameinfo.getromname(), gameinfo.getromhash(), gameinfo.indatabase()");
		CHECK(named == "[\"walker\", \"" + std::string(hex, 40) + "\", false]");
		if (named != "[\"walker\", \"" + std::string(hex, 40) + "\", false]") std::fprintf(stderr, "gameinfo said %s\n", named.c_str());
	}
	const std::string size = lua1("client.bufferwidth(), client.bufferheight()");
	CHECK(size != "[256, 192]" && size.rfind("[", 0) == 0 && size.find("error") == std::string::npos);
	CHECK(lua1("client.getwindowsize()") == "[2]");
	CHECK(lua1("client.setwindowsize(3) return client.getwindowsize()") == "[3]" && resized == 1);
	CHECK(lua1("client.setwindowsize(11) return client.getwindowsize()") == "[3]" && resized == 1);
	session.holdTurbo(true);
	CHECK(lua1("client.isturbo(), client.is_rewinding(), client.isseeking()") == "[true, false, false]");
	session.holdTurbo(false);
	/* a few frames, then the game as a project */
	for (int i = 0; i < 6; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 6; }, 20));
	CHECK(session.run("saveProject", {(dir / "walker.chimeraProject").string()}, error).has_value());
	CHECK(d.until([&] { return session.hasProject.get() && !session.projectPath.get().empty(); }, 20));
	/* the lag count: set, and the frames after add to it */
	CHECK(lua1("emu.setlagcount(50) return emu.lagcount()") == "[50]");
	CHECK(lua1("emu.setislagged(true) return emu.islagged(), emu.lagcount()") == "[true, 51]");
	CHECK(lua1("emu.setislagged(false) return emu.islagged(), emu.lagcount()") == "[false, 50]");
	/* the movie */
	CHECK(lua1("movie.startsfromsavestate(), movie.getheader().Platform ~= nil") == "[false, false]");
	/* comments and subtitles are gone from Chimera (owner, 2026-11-01, issue 440) */
	CHECK(lua1("return movie.getcomments == nil, movie.getsubtitles == nil") == "[true, true]");
	CHECK(lua1("movie.getinputasmnemonic(0), movie.getinputasmnemonic(100000)").rfind("[\"|", 0) == 0);
	CHECK(lua1("movie.getinputasmnemonic(100000)") == "[\"\"]");
	CHECK(lua1("movie.getrerecordcounting()") == "[true]");
	CHECK(lua1("movie.setrerecordcount(77) return movie.getrerecordcount()") == "[77]");
	CHECK(lua1("movie.setrerecordcounting(false) return movie.getrerecordcounting()") == "[false]");
	/* not counting: an edit over work done adds none once the machine takes it (it goes back and on) */
	auto editOverWorkDone = [&] {
		const int64_t at = session.frame.get();
		roll.run("toggle", {int64_t{1}, int64_t{0}}, error);
		session.run("frameAdvance", {}, error);
		d.until([&] { return session.frame.get() == at + 1; }, 20);
		d.until([] { return false; }, 0.3);
	};
	editOverWorkDone();
	CHECK(lua1("movie.getrerecordcount()") == "[77]");
	/* counting again: it adds one */
	CHECK(lua1("movie.setrerecordcounting(true)") == "[]");
	editOverWorkDone();
	CHECK(lua1("movie.getrerecordcount()") == "[78]");
	/* show_future: after a frame, frames played ahead until the function says enough, the machine put back */
	session.setFutureTurn([&lua](int64_t played) { return lua.ask("__chimera_future", {Value(played)}) == "true"; });
	CHECK(lua1("seen = {} future = client.show_future(function(n) seen[#seen + 1] = n return n == 3 end, 10) return #future") == "[36]");
	{
		const int64_t at = session.frame.get();
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == at + 1; }, 20));
		CHECK(lua1("emu.framecount(), table.concat(seen, ',')") == "[" + std::to_string(at + 1) + ", \"0,1,2,3\"]");
		/* the machine's own frame counter: put back, not three ahead */
		const std::string machineFrame = lua1("emu.getregister('Frame')");
		const std::string ahead = lua1("memory.hash_region(0, 256)");
		/* the same frame played without it: the same machine (each run_lua is a
		 * script of its own, so its function goes as the console's Remove All takes it) */
		CHECK(console.run("removeAllFunctions", {}, error).has_value() && lua1("seen = {} return #seen") == "[0]");
		session.run("seek", {at}, error);
		CHECK(d.until([&] { return session.frame.get() == at; }, 20));
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == at + 1; }, 20));
		CHECK(lua1("memory.hash_region(0, 256)") == ahead && lua1("#seen") == "[0]");
		CHECK(lua1("emu.getregister('Frame')") == machineFrame && machineFrame.find("error") == std::string::npos);
		/* the most: the function asked once more when it is reached, as Chimera's */
		CHECK(lua1("seen = {} future = client.show_future(function(n) seen[#seen + 1] = n return false end, 2)") == "[]");
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == at + 2; }, 20));
		CHECK(lua1("table.concat(seen, ','), client.show_future(print, 0)") == "[\"0,1,2\", \"00000000-0000-0000-0000-000000000000\"]");
		CHECK(console.run("removeAllFunctions", {}, error).has_value());
	}
	/* a script's padding stays while it runs, a script started and ended
	 * beside it notwithstanding, and goes once no script runs (issue 562) */
	{
		/* the scripts above kept running by their functions stopped first */
		lua.stopAll();
		CHECK(!lua.running());
		console.run("openScript", {scriptFile("client.SetGameExtraPadding(0, 0, 30, 0)\nclient.SetClientExtraPadding(5, 0, 0, 0)\n"
			"for i = 1, 3 do emu.frameadvance() end\n", "padded")}, error);
		CHECK(d.until([&] { return display.padRight.get() == 30 && display.clientLeft.get() == 5; }, 10));
		CHECK(lua1("return 1") == "[1]");
		CHECK(display.padRight.get() == 30 && display.clientLeft.get() == 5);
		/* the scripts' turns after each frame, as the window gives them */
		session.setScriptTurns([&lua] { lua.frameStart(); }, [&lua] { lua.frameDone(); });
		for (int i = 0; i < 4; i++)
		{
			const int64_t at = session.frame.get();
			session.run("frameAdvance", {}, error);
			d.until([&] { return session.frame.get() == at + 1; }, 20);
		}
		CHECK(d.until([&] { return display.padRight.get() == 0 && display.clientLeft.get() == 0; }, 10));
		CHECK(!lua.running());
		session.setScriptTurns({}, {});
	}
	/* sleep: the scripts' thread waits */
	const auto before = std::chrono::steady_clock::now();
	CHECK(lua1("client.sleep(30) client.exactsleep(20)") == "[]");
	CHECK(std::chrono::steady_clock::now() - before >= std::chrono::milliseconds(50));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	CHECK(lua1("gameinfo.getstatus(), gameinfo.getromname(), gameinfo.getromhash(), gameinfo.indatabase()") == "[\"GoodDump\", \"Null\", \"\", true]");
	fs::remove_all(dir, ec);
	return true;
}

/* Turbo seek, as Chimera's: a long way gone in pieces, so Cancel Seek (a
 * pause) stops it part way on the frame it reached; left alone it lands on
 * its frame */
bool turboSeekCancel(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-turbo-seek-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	CHECK(session.run("saveProject", {(dir / "walker.chimeraProject").string()}, error).has_value());
	CHECK(d.until([&] { return session.hasProject.get(); }, 20));
	/* a movie long enough to take a while, and nothing kept to go back to but the start */
	const int64_t length = 400000;
	CHECK(roll.run("fill", {length}, error).has_value());
	CHECK(d.until([&] { return roll.frameCount.get() >= length; }, 20));
	session.greenzonePeriod.set(0);
	session.turboSeek.set(true);
	/* left alone: on its frame */
	CHECK(session.run("seek", {int64_t{5000}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 5000 && session.seekingTo.get() == -1; }, 60));
	/* stopped part way: where it reached, the seek over */
	CHECK(session.run("seek", {length - 1}, error).has_value());
	CHECK(d.until([&] { return session.seekingTo.get() == length - 1 && session.frame.get() > 5000; }, 20));
	CHECK(session.run("pause", {}, error).has_value());
	CHECK(d.until([&] { return session.seekingTo.get() == -1; }, 20));
	d.until([] { return false; }, 0.5);
	const int64_t stoppedAt = session.frame.get();
	std::printf("turbo seek stopped at frame %lld of %lld\n", static_cast<long long>(stoppedAt), static_cast<long long>(length - 1));
	CHECK(stoppedAt > 5000 && stoppedAt < length - 1);
	d.until([] { return false; }, 0.5);
	CHECK(session.frame.get() == stoppedAt);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	fs::remove_all(dir, ec);
	return true;
}

bool luaTastudio(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	LuaBridge lua;
	LuaConsoleViewModel console(d, lua);
	lua.add(session);
	lua.add(roll);
	lua.add(branches);
	lua.add(console);
	Connection zoneCalls = session.greenzoneInvalidated.connect([&lua](int64_t f) { lua.callHook("__chimera_greenzone_invalidated", f); });
	Connection branchLoads = branches.branchLoaded.connect([&lua](int64_t i) { lua.callHook("__chimera_branch_loaded", i); });
	Connection branchSaves = branches.branchSaved.connect([&lua](int64_t i) { lua.callHook("__chimera_branch_saved", i); });
	Connection branchRemoves = branches.branchRemoved.connect([&lua](int64_t i) { lua.callHook("__chimera_branch_removed", i); });
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-tastudio-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	std::string error;
	session.cacheFolder.set((dir / "cache").string());
	auto said = [&](const std::string &start) {
		std::string found;
		RowModel *out = console.rowLists()[0].model;
		for (int64_t i = 0; i < out->rowCount(); i++)
		{
			std::string line;
			fromValue(out->cell(i, 0), line);
			/* console.log puts tabs between its values, as Chimera's */
			std::replace(line.begin(), line.end(), '\t', ' ');
			if (line.rfind(start, 0) == 0) found = line;
		}
		return found;
	};
	/* nothing open: TAStudio is not engaged */
	console.run("openScript", {scriptFile("console.log('alone', tastudio.engaged(), tastudio.islag(0))", "alone")}, error);
	CHECK(d.until([&] { return !said("alone ").empty(); }, 10) && said("alone ") == "alone False nil");
	console.run("stopAll", {}, error);
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	for (int i = 0; i < 6; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 6; }, 30));
	CHECK(session.run("saveProject", {(dir / "walker.chimeraProject").string()}, error).has_value());
	CHECK(d.until([&] { return session.hasProject.get() && !session.projectPath.get().empty(); }, 20));
	console.run("openScript", {scriptFile(R"(
console.log("engaged", tastudio.engaged(), tastudio.islag(1000))
local seen = {}
tastudio.ongreenzoneinvalidated(function(f) seen[#seen + 1] = "zone " .. f end)
tastudio.onbranchsave(function(i) seen[#seen + 1] = "save " .. i end)
tastudio.onbranchload(function(i) seen[#seen + 1] = "load " .. i end)
tastudio.onbranchremove(function(i) seen[#seen + 1] = "remove " .. i end)
function seenSoFar() return table.concat(seen, ", ") end
tastudio.submitinputchange(2, "P1 A", true)
tastudio.submitinsertframes(1, 2)
tastudio.submitinsertframes(100, 2)
tastudio.applyinputchanges()
console.log("edits", movie.getinput(4)["P1 A"], movie.getinput(2)["P1 A"], movie.length())
tastudio.setmarker(3, "here")
console.log("markers", tastudio.getmarker(3), tastudio.getmarker(0), tastudio.getmarker(5), tastudio.find_marker_on_or_before(5), #tastudio.get_frames_with_markers())
tastudio.setbranchtext("first try")
chimera.branches.create()
local b = tastudio.getbranches()
console.log("branches", b[0].Text, b[0].Frame, tastudio.get_branch_index_by_id(b[0].Id), tastudio.getbranchinput(b[0].Id, 4)["P1 A"], tastudio.getbranchinput(b[0].Id, 3)["P1 A"])
tastudio.setbranchtext("renamed", 0)
console.log("renamed", tastudio.getbranches()[0].Text)
tastudio.setlag(0, true)
local wasLag = tastudio.islag(0)
tastudio.setlag(0, nil)
console.log("lag", wasLag, tastudio.islag(0))
console.log("misc", tastudio.getrecording(), tastudio.getselection()[0] == nil)
tastudio.addcolumn("xp", "XP", 40)
tastudio.onqueryitemtext(function(row, col) if col == "xp" then return row * 10 end end)
tastudio.onqueryitembg(function(row, col) if col == "P1 A" then return 0xFF102030 end end)
tastudio.onqueryitemicon(function(row, col) if col == "P1 B" and row == 1 then return "/icons/b.png" end end)
tastudio.clearIconCache()
)", "tastudio")}, error);
	CHECK(console.running.get());
	CHECK_TEXT(said("engaged "), "engaged True nil");
	CHECK_TEXT(said("edits "), "edits True False 8");
	CHECK_TEXT(said("markers "), "markers here Run start nil 4 4");
	CHECK_TEXT(said("branches "), "branches first try 6 0 True False");
	CHECK_TEXT(said("renamed "), "renamed renamed");
	CHECK_TEXT(said("lag "), "lag True nil");
	CHECK_TEXT(said("misc "), "misc False True");
	/* the roll's drawing asks the script about cells; its own column listed */
	CHECK(roll.scriptQueries.get() && roll.scriptColumns.get().find("\"name\": \"xp\"") != std::string::npos);
	CHECK(lua.query("__chimera_query_text", 7, "xp") == "70" && lua.query("__chimera_query_text", 7, "P1 A").empty());
	CHECK(lua.query("__chimera_query_bg", 3, "P1 A") == "#FF102030" && lua.query("__chimera_query_bg", 3, "xp").empty());
	CHECK(lua.query("__chimera_query_icon", 1, "P1 B") == "/icons/b.png" && lua.query("__chimera_query_icon", 2, "P1 B").empty());
	/* a whole drawing's cells asked at once give the same answers (issue 476);
	 * the colours' question counted, to see below that it is not asked once
	 * no script answers it */
	lua.execute("__bg_asked = 0 local bg = __chimera_query_bg __chimera_query_bg = function(...) __bg_asked = __bg_asked + 1 return bg(...) end "
		"function __bg_count() return __bg_asked end");
	std::vector<LuaBridge::Cell> cells = {{1, 7, "xp", {}}, {0, 3, "P1 A", {}}, {2, 1, "P1 B", {}}, {1, 7, "P1 A", {}}, {0, 3, "xp", {}}};
	lua.query(cells);
	CHECK(cells[0].answer == "70" && cells[1].answer == "#FF102030" && cells[2].answer == "/icons/b.png" && cells[3].answer.empty() && cells[4].answer.empty());
	CHECK_TEXT(lua.ask("__bg_count"), "2");
	CHECK(roll.iconEpoch.get() == 1);
	{
		/* the callbacks: the edits, the branch made once its state is kept, loaded, removed */
		CHECK(d.until([&] { return branches.made.get() >= 1; }, 30));
		std::string why;
		branches.run("load", {int64_t{0}}, error);
		CHECK(d.until([&] { return branches.loads.get() >= 1; }, 30));
		branches.run("remove", {int64_t{0}}, error);
		CHECK(lua.run("console.log('seen', seenSoFar())", "seen", why));
		const std::string seen = said("seen ");
		CHECK(seen.rfind("seen zone 2, zone 1", 0) == 0 && seen.find("save 0") != std::string::npos);
		CHECK(seen.find("load 0") != std::string::npos && seen.find("remove 0") != std::string::npos);
	}
	{
		/* a second script names "xp" too and adds its own (issue 475): one "xp", the newest header; stopped, its own
		 * goes and "xp" stays for the first; started again, still one of each */
		auto columns = [&](const std::string &name) {
			const std::string all = roll.scriptColumns.get(), key = "\"name\": \"" + name + "\"";
			int n = 0;
			for (size_t at = all.find(key); at != std::string::npos; at = all.find(key, at + 1)) n++;
			return n;
		};
		console.run("openScript", {scriptFile("tastudio.addcolumn(\"xp\", \"XP again\", 50)\n"
			"tastudio.addcolumn(\"mine\", \"Mine\", 20)\nwhile true do emu.frameadvance() end\n", "second")}, error);
		CHECK(d.until([&] { return columns("mine") == 1; }, 10));
		CHECK(columns("xp") == 1 && roll.scriptColumns.get().find("\"XP again\"") != std::string::npos);
		console.run("toggleRow", {int64_t{2}}, error);
		CHECK(d.until([&] { return columns("mine") == 0; }, 10));
		CHECK(columns("xp") == 1);
		console.run("toggleRow", {int64_t{2}}, error);
		CHECK(d.until([&] { return columns("mine") == 1; }, 10));
		CHECK(columns("xp") == 1);
	}
	/* the script stopped: what it registered goes with it */
	lua.stopAll();
	CHECK(!roll.scriptQueries.get() && roll.scriptColumns.get() == "[]" && lua.query("__chimera_query_text", 7, "xp").empty());
	std::vector<LuaBridge::Cell> unanswered = {{0, 3, "P1 A", {}}, {1, 7, "xp", {}}};
	lua.query(unanswered);
	CHECK(unanswered[0].answer.empty() && unanswered[1].answer.empty());
	CHECK_TEXT(lua.ask("__bg_count"), "2");
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	std::error_code ec;
	fs::remove_all(dir, ec);
	return true;
}

/* An encode that starts on frame 0 starts from the machine powered on, not from
 * the state stored for frame 0 (issue 639). The synthetic core is set to show a
 * wrong picture for five frames after any state is loaded, as a core whose
 * states do not keep the picture does: the pictures of an encode from 0 must be
 * the ones of a run from power-on, and the machine, its state history and its
 * frame must come back as they were. No ffmpeg is needed: the frames are taken
 * as the encoder is given them. */
bool encodeFromPowerOn(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-poweron-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	std::string error;
	session.cacheFolder.set((dir / "cache").string());
	const fs::path project = gameProject(package, (dir / "walker.testrom").string(), dir / "walker.chimeraProject");
	{
		const char *err = nullptr;
		ce_project *p = ce_project_open(project.string().c_str(), &err);
		CHECK(p != nullptr);
		if (p == nullptr) return false;
		ce_project_set_settings_text(p, "{\"garbleAfterLoad\":5}", &err);
		ce_project_save(p, project.string().c_str(), &err);
		ce_project_free(p);
	}
	session.run("openProject", {project.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	auto hashOf = [](ce_session *s) {
		uint64_t h = 1469598103934665603ull;
		const uint32_t *px = ce_session_video(s);
		const size_t n = static_cast<size_t>(ce_session_video_width(s)) * static_cast<size_t>(ce_session_video_height(s));
		for (size_t i = 0; px != nullptr && i < n; i++) h = (h ^ px[i]) * 1099511628211ull;
		return h;
	};
	auto stateHash = [&] {
		uint64_t h = 1469598103934665603ull;
		session.onMachineWait([&](ce_session *s) {
			uint64_t len = 0;
			const uint8_t *b = ce_session_save_state(s, &len);
			for (uint64_t i = 0; b != nullptr && i < len; i++) h = (h ^ b[i]) * 1099511628211ull;
		});
		return h;
	};
	/* the pictures of a run from power-on: after frames 1 to 10 */
	std::map<int64_t, uint64_t> fresh;
	for (int64_t f = 1; f <= 30; f++)
	{
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == f; }, 30));
		if (f <= 10) session.onMachineWait([&](ce_session *s) { fresh[f] = hashOf(s); });
	}
	CHECK(session.run("saveProject", {project.string()}, error).has_value());
	CHECK(d.until([&] { return session.hasProject.get() && !session.projectPath.get().empty(); }, 20));
	/* the machine on frame 20 by a state load, with a picture the game has not drawn since */
	session.run("seek", {int64_t{20}}, error);
	CHECK(d.until([&] { return session.frame.get() == 20; }, 30));
	const uint64_t stateBefore = stateHash();
	int64_t greenCount = 0, greenNear = 0, greenFar = 0;
	session.onMachineWait([&](ce_session *s) {
		greenCount = ce_session_greenzone_count(s);
		greenNear = ce_session_greenzone_nearest(s, 20);
		greenFar = ce_session_greenzone_nearest(s, 29);
	});
	CHECK(greenCount > 10 && greenNear == 20);
	const int64_t rerecords = session.rerecords.get();
	const int64_t opens = session.opens.get();
	std::vector<std::pair<int64_t, uint64_t>> got;
	bool lentWhileRunning = true;
	int ended = -1;
	std::string why;
	const auto began = std::chrono::steady_clock::now();
	session.borrowMachine(0, 9, [&](ce_session *s, std::string &) {
		got.emplace_back(ce_session_frame(s), hashOf(s));
		lentWhileRunning = lentWhileRunning && session.run("borrowed", {}, error).has_value();
		return true;
	}, [] {}, [&](int e, std::string w) { ended = e; why = w; });
	CHECK(d.until([&] { return ended >= 0; }, 120));
	CHECK(ended == 0 && why.empty());
	std::printf("encode of 10 frames from power-on, with the machine given back: %.0f ms\n",
		std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
	CHECK(got.size() == 10);
	/* every picture of the encode is the one a run from power-on drew */
	int same = 0;
	for (const auto &[f, h] : got)
		if (fresh.count(f) != 0 && fresh[f] == h) same++;
	CHECK(same == 10);
	CHECK(lentWhileRunning);
	/* handed back as it was: the frame, the state, the history, the counts; nothing said of a restart */
	CHECK(session.frame.get() == 20 && !session.running.get() && session.isOpen.get());
	CHECK(session.rerecords.get() == rerecords && inputs.size() == 30);
	CHECK(session.opens.get() == opens && !session.restarted.get());
	CHECK(stateHash() == stateBefore);
	int64_t countAfter = 0, nearAfter = 0, farAfter = 0;
	session.onMachineWait([&](ce_session *s) {
		countAfter = ce_session_greenzone_count(s);
		nearAfter = ce_session_greenzone_nearest(s, 20);
		farAfter = ce_session_greenzone_nearest(s, 29);
	});
	CHECK(countAfter == greenCount && nearAfter == greenNear && farAfter == greenFar);
	/* and it still plays on */
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 21; }, 30));
	/* an encode that starts later is as it was: from the stored state */
	ended = -1;
	session.borrowMachine(5, 9, [](ce_session *, std::string &) { return true; }, [] {}, [&](int e, std::string w) { ended = e; why = w; });
	CHECK(d.until([&] { return ended >= 0; }, 120));
	CHECK(ended == 0 && session.frame.get() == 21);
	/* a machine that cannot be opened again: the encode fails, and says so. Where an open
	 * file cannot be deleted (Windows: the machine still has the game open) this is left out */
	std::error_code gone;
	if (!fs::remove(dir / "walker.testrom", gone))
		std::printf("SKIP encode from power-on, game missing: the game file cannot be deleted while it is open (%s)\n", gone.message().c_str());
	else
	{
		ended = -1;
		why.clear();
		session.borrowMachine(0, 9, [](ce_session *, std::string &) { return true; }, [] {}, [&](int e, std::string w) { ended = e; why = w; });
		CHECK(d.until([&] { return ended >= 0; }, 120));
		CHECK(ended == 2 && !why.empty());
		std::printf("encode from power-on, game missing: %s\n", why.c_str());
		/* the project was saved before it was closed: its file holds the 30 frames of the run */
		CHECK(why.find(project.string()) != std::string::npos);
		{
			const char *err = nullptr;
			ce_project *saved = ce_project_open(project.string().c_str(), &err);
			CHECK(saved != nullptr);
			if (saved != nullptr)
			{
				uint64_t len = 0;
				const char *text = ce_project_log_text(saved, &len);
				ce_movie_log *log = ce_movie_log_new();
				if (text != nullptr) ce_movie_log_parse(log, text, len);
				CHECK(ce_movie_log_count(log) == 30);
				ce_movie_log_free(log);
				ce_project_free(saved);
			}
		}
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	std::error_code ec;
	fs::remove_all(dir, ec);
	return true;
}

/* Chimera's Encode Video: frames 5 to 14 of a project's run, both
 * included, written by the ffmpeg the build ships; the file holds exactly
 * those, counted by that ffmpeg; the machine is handed back on the frame it
 * was borrowed from, paused as it was; stopping early leaves a file that
 * plays. Skipped (said) without an ffmpeg. */
bool encodeVideo(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	session.turboSeek.set(true);
	EncoderViewModel encoder(d, session, ".");
	{
		/* Current size: the machine's picture times the window's scale, and
		 * 640 x 480 before the first picture */
		std::string why;
		encoder.run("currentSize", {int64_t{256}, int64_t{224}, int64_t{3}}, why);
		CHECK(why.empty() && encoder.width.get() == 768 && encoder.height.get() == 672);
		encoder.run("currentSize", {int64_t{0}, int64_t{0}, int64_t{2}}, why);
		CHECK(encoder.width.get() == 640 && encoder.height.get() == 480);
	}
	const std::string ffmpeg = encoder.ffmpegPath();
	if (ffmpeg.empty())
	{
		std::printf("SKIP encodeVideo: no ffmpeg (CHIMERA_FFMPEG)\n");
		return true;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-encode-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	std::string error;
	session.cacheFolder.set((dir / "cache").string());
	/* no project: no encode */
	encoder.fromFrame.set(5);
	encoder.toFrame.set(14);
	encoder.output.set((dir / "run.mkv").string());
	CHECK(!encoder.run("start", {}, error) && error.find("Open a project first") != std::string::npos);
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	for (int i = 0; i < 30; i++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 30; }, 30));
	CHECK(session.run("saveProject", {(dir / "walker.chimeraProject").string()}, error).has_value());
	CHECK(d.until([&] { return session.hasProject.get() && !session.projectPath.get().empty(); }, 20));
	/* the box follows the command: the preset's name, the container's extension */
	encoder.run("usePreset", {int64_t{5}}, error);
	CHECK(encoder.preset.get() == "encoder.preset_444" && encoder.output.get() == (dir / "run.mkv").string());
	encoder.commandLine.set("-c:v ffv1 -c:a pcm_s16le -f matroska");
	CHECK(encoder.preset.get() == "encoder.preset_own");
	session.run("seek", {int64_t{20}}, error);
	CHECK(d.until([&] { return session.frame.get() == 20; }, 30));
	const int64_t rerecords = session.rerecords.get();
	error.clear();
	CHECK(encoder.run("start", {}, error).has_value() && error.empty());
	CHECK(d.until([&] { return encoder.phase.get() != "encoding"; }, 120));
	CHECK(encoder.phase.get() == "done" && encoder.framesDone.get() == 10);
	std::printf("encode: %s\n", encoder.status.get().c_str());
	/* handed back where it was, paused, the run untouched */
	CHECK(session.frame.get() == 20 && !session.running.get() && session.rerecords.get() == rerecords && inputs.size() == 30);
	/* the frames in the file, counted by the ffmpeg the build ships */
	auto framesIn = [&](const fs::path &file) {
		Subprocess count;
		std::string why;
		if (!count.start(ffmpeg, {"-hide_banner", "-i", file.string(), "-map", "0:v:0", "-f", "null", "-"}, why)) return int64_t{-1};
		count.closeInput();
		count.wait(-1);
		const std::string tail = count.errorTail();
		const size_t at = tail.rfind("frame=");
		return at == std::string::npos ? int64_t{-1} : static_cast<int64_t>(std::atoll(tail.c_str() + at + 6));
	};
	CHECK(framesIn(dir / "run.mkv") == 10);
	/* the same without syncing to the sound: a frame each time */
	encoder.audioSync.set(false);
	encoder.output.set((dir / "nosync.mkv").string());
	encoder.fromFrame.set(0);
	encoder.toFrame.set(29);
	CHECK(encoder.run("start", {}, error).has_value());
	CHECK(d.until([&] { return encoder.phase.get() != "encoding"; }, 120));
	CHECK(encoder.phase.get() == "done" && framesIn(dir / "nosync.mkv") == 30);
	/* a size of its own, padded */
	encoder.resize.set(true);
	encoder.width.set(320);
	encoder.height.set(200);
	encoder.pad.set(true);
	encoder.output.set((dir / "sized.mkv").string());
	CHECK(encoder.run("start", {}, error).has_value());
	CHECK(d.until([&] { return encoder.phase.get() != "encoding"; }, 120));
	CHECK(encoder.phase.get() == "done" && framesIn(dir / "sized.mkv") == 30);
	/* a frame rate of its own (issue 547): the 30 frames of the 60 a second
	 * game at 120 are half a second of 120, each frame there twice */
	encoder.resize.set(false);
	encoder.frameRate.set(500);
	CHECK(encoder.frameRate.get() == 240);
	encoder.frameRate.set(120);
	encoder.changeFrameRate.set(true);
	encoder.output.set((dir / "rate.mkv").string());
	CHECK(encoder.run("start", {}, error).has_value());
	CHECK(d.until([&] { return encoder.phase.get() != "encoding"; }, 120));
	{
		const int64_t n = framesIn(dir / "rate.mkv");
		CHECK(encoder.phase.get() == "done" && n >= 58 && n <= 62);
	}
	encoder.changeFrameRate.set(false);
	/* Capture OSD takes Capture Lua with it, and Capture Lua off takes the OSD, as Chimera's boxes */
	encoder.captureOsd.set(true);
	CHECK(encoder.captureLua.get());
	encoder.captureLua.set(false);
	CHECK(!encoder.captureOsd.get());
	/* Capture Lua: each frame is handed to the window, at its own size, to have
	 * what is drawn over it put in; scripts have their turns as it plays */
	{
		LuaBridge lua;
		lua.add(session);
		lua.toScripts = [&session](const std::function<void()> &job) { return session.onMachineThreadWait(job); };
		lua.toWindow = [&session](const std::function<void()> &job) { return session.onWindowWait(job); };
		session.setScriptTurns([&lua] { lua.frameStart(); }, [&lua] { lua.frameDone(); });
		CHECK(lua.run("ended = 0 event.onframeend(function() ended = ended + 1 end)", "count", error));
		int composed = 0, withOsd = 0, elsewhere = 0, w = 0, h = 0;
		double shownW = 0, shownH = 0;
		const auto window = std::this_thread::get_id();
		encoder.compose = [&](std::vector<uint32_t> &pixels, int32_t &pw, int32_t &ph, double sw, double sh, bool osd) {
			composed++;
			withOsd += osd;
			elsewhere += std::this_thread::get_id() != window;
			shownW = sw;
			shownH = sh;
			/* the OSD's picture is the window's, at its picture area's size: here three times the shown size */
			if (osd)
			{
				pw = static_cast<int32_t>(sw) * 3;
				ph = static_cast<int32_t>(sh) * 3;
				pixels.assign(static_cast<size_t>(pw) * ph, 0xFF000000u);
			}
			w = pw;
			h = ph;
			pixels[0] = 0xFF123456u;
		};
		encoder.captureLua.set(true);
		encoder.audioSync.set(false);
		encoder.commandLine.set("-an -f rawvideo -pix_fmt bgra");
		encoder.output.set((dir / "lua.raw").string());
		encoder.fromFrame.set(0);
		encoder.toFrame.set(9);
		CHECK(encoder.run("start", {}, error).has_value());
		CHECK(d.until([&] { return encoder.phase.get() != "encoding"; }, 120));
		CHECK(encoder.phase.get() == "done" && composed == 10 && withOsd == 0 && elsewhere == 0 && w > 0 && h > 0);
		/* in every frame of the file */
		const std::string raw = readFile(dir / "lua.raw");
		bool marked = raw.size() == static_cast<size_t>(w) * h * 4 * 10;
		for (size_t f = 0; marked && f < 10; f++)
			marked = std::memcmp(raw.data() + f * static_cast<size_t>(w) * h * 4, "\x56\x34\x12\xFF", 4) == 0;
		CHECK(marked);
		std::vector<std::string> said;
		lua.onLog = [&](const std::string &l) { said.push_back(l); };
		/* an encode from frame 0 powers the machine on again rather than seeking (issue 639), so
		 * there is no landing at the start: ten frames, then the frame given back lands (a seek's
		 * landing is a frame's end) */
		CHECK(lua.run("print(ended)", "ended", error) && !said.empty() && said.back() == "11");
		/* Capture OSD: the picture as the window shows it, at the size of
		 * its picture area, as Chimera's; the machine's 128x120 picture is
		 * shown 256x240 */
		const int32_t machineW = w, machineH = h;
		encoder.captureOsd.set(true);
		encoder.output.set((dir / "osd.raw").string());
		CHECK(encoder.run("start", {}, error).has_value());
		CHECK(d.until([&] { return encoder.phase.get() != "encoding"; }, 120));
		CHECK(encoder.phase.get() == "done" && composed == 20 && withOsd == 10);
		CHECK(machineW == 128 && machineH == 120 && shownW == 256 && shownH == 240 && w == 768 && h == 720);
		const std::string osdRaw = readFile(dir / "osd.raw");
		CHECK(osdRaw.size() == static_cast<size_t>(w) * h * 4 * 10 && std::memcmp(osdRaw.data(), "\x56\x34\x12\xFF", 4) == 0);
		session.setScriptTurns({}, {});
		encoder.compose = nullptr;
		encoder.captureLua.set(false);
		encoder.commandLine.set("-c:v ffv1 -c:a pcm_s16le -f matroska");
		encoder.audioSync.set(true);
		encoder.fromFrame.set(0);
		encoder.toFrame.set(29);
	}
	/* stopped before its first frame: given back, and no file (one opens with its first frame) */
	encoder.resize.set(false);
	encoder.output.set((dir / "stopped.mkv").string());
	CHECK(encoder.run("start", {}, error).has_value());
	encoder.run("stop", {}, error);
	CHECK(d.until([&] { return encoder.phase.get() != "encoding"; }, 120));
	CHECK(encoder.phase.get() == "stopped" && session.frame.get() == 20 && !fs::exists(dir / "stopped.mkv"));
	/* an ffmpeg that refuses the command says why */
	encoder.commandLine.set("-c:v no-such-codec -f matroska");
	encoder.output.set((dir / "bad.mkv").string());
	CHECK(encoder.run("start", {}, error).has_value());
	CHECK(d.until([&] { return encoder.phase.get() != "encoding"; }, 120));
	CHECK(encoder.phase.get() == "failed" && encoder.status.get().find("ffmpeg") != std::string::npos && session.frame.get() == 20);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* a picture shown in another shape than its pixels' (a PC-98's 640x400
	 * shown 4:3) is written in that shape, and the YouTube presets make it
	 * that shape in square pixels; the lossless presets give back every
	 * pixel (issue 375) */
	{
		CHECK((EncoderViewModel::pixelShape(640, 400, 640, 480) == std::pair<int64_t, int64_t>{5, 6}));
		CHECK((EncoderViewModel::pixelShape(320, 240, 320, 240) == std::pair<int64_t, int64_t>{1, 1}));
		CHECK((EncoderViewModel::pixelShape(320, 240, 0, 0) == std::pair<int64_t, int64_t>{1, 1}));
		/* a dithered picture: black and white, red and blue, a ramp */
		const int32_t w = 640, h = 400;
		std::vector<uint32_t> picture(static_cast<size_t>(w) * h);
		for (int32_t y = 0; y < h; y++)
			for (int32_t x = 0; x < w; x++)
				picture[static_cast<size_t>(y) * w + x] = 0xFF000000u |
					(x < 200 ? ((x + y) % 2 ? 0xFFFFFFu : 0) : x < 400 ? ((x + y) % 2 ? 0xFF0000u : 0x0000FFu)
								: static_cast<uint32_t>((x * 255 / w) << 16 | (y * 255 / h) << 8 | 128));
		auto encode = [&](const std::string &command, const fs::path &out) {
			Subprocess ff;
			std::string why;
			std::vector<std::string> args = {"-y", "-f", "nut", "-i", "-"};
			for (const std::string &word : splitCommandLine(command)) args.push_back(word);
			args.push_back(out.string());
			if (!ff.start(ffmpeg, args, why)) return false;
			{
				NutMuxer mux(w, h, 60, 1, 44100, 2, [&ff](const uint8_t *data, size_t size) { return ff.write(data, size); }, 5, 6);
				const std::vector<int16_t> quiet(735 * 2, 0);
				for (int i = 0; i < 3; i++) mux.writeVideo(picture.data(), picture.size()), mux.writeAudio(quiet.data(), quiet.size());
				mux.finish();
			}
			ff.closeInput();
			return ff.wait(-1) == 0;
		};
		/* what ffmpeg says of a file, every line */
		auto described = [&](const fs::path &file) {
			Subprocess probe;
			std::string why, said;
			probe.onLine = [&said](const std::string &line) { said += line + "\n"; };
			if (!probe.start(ffmpeg, {"-hide_banner", "-i", file.string()}, why)) return std::string();
			probe.closeInput();
			probe.wait(-1);
			return said;
		};
		CHECK(encode("-c:v utvideo -f matroska", dir / "shape.mkv") && described(dir / "shape.mkv").find("640x400, SAR 5:6 DAR 4:3") != std::string::npos);
		const auto &presets = EncoderViewModel::presets();
		CHECK(encode(presets[2].command, dir / "youtube.mp4") && described(dir / "youtube.mp4").find("2880x2160 [SAR 1:1 DAR 4:3]") != std::string::npos);
		for (const auto &p : presets)
		{
			if (std::string(p.key).find("_rgb") == std::string::npos && std::string(p.key) != "encoder.preset_ut_video") continue;
			const fs::path out = dir / "lossless.mkv", raw = dir / "lossless.raw";
			std::error_code gone;
			fs::remove(raw, gone);
			Subprocess back;
			std::string why;
			const bool written = encode(p.command, out) && back.start(ffmpeg, {"-y", "-i", out.string(), "-vframes", "1", "-f", "rawvideo",
				"-pix_fmt", "bgra", raw.string()}, why) && (back.closeInput(), back.wait(-1) == 0);
			const std::string bytes = readFile(raw);
			bool same = written && bytes.size() == picture.size() * 4;
			for (size_t i = 0; same && i < picture.size(); i++)
				same = (reinterpret_cast<const uint32_t *>(bytes.data())[i] | 0xFF000000u) == picture[i];
			std::printf("%s: %s\n", p.key, same ? "every pixel kept" : "changed");
			CHECK(same && described(out).find("Audio: flac") != std::string::npos);
		}
		/* every format Encode Video offers is one the ffmpeg the build ships
		 * can write: it is built with only what they use (issue 492) */
		for (const auto &p : presets)
		{
			const fs::path out = dir / ("preset." + EncoderViewModel::extensionOf(p.command));
			std::error_code gone;
			fs::remove(out, gone);
			const bool written = encode(p.command, out) && fs::exists(out) && fs::file_size(out) > 0;
			std::printf("%s: %s\n", p.key, written ? "written" : "refused");
			CHECK(written);
		}
	}
	std::error_code ec;
	fs::remove_all(dir, ec);
	return true;
}

/* the NUT stream's own rules: the magic, the headers' start codes, and the
 * picture and sound interleaved by time */
void nutMuxer()
{
	std::vector<uint8_t> out;
	NutMuxer m(2, 1, 60, 1, 44100, 2, [&](const uint8_t *p, size_t n) {
		out.insert(out.end(), p, p + n);
		return true;
	});
	CHECK(out.size() > 25 && std::memcmp(out.data(), "nut/multimedia container", 25) == 0);
	const uint32_t px[2] = {0xFF0000FFu, 0xFF00FF00u};
	std::vector<int16_t> sound(735 * 2, 7);
	CHECK(m.writeVideo(px, 2) && m.writeAudio(sound.data(), sound.size()) && m.writeVideo(px, 2) && m.finish());
	/* the syncpoint start code begins each frame: two pictures, a sound, two ends */
	size_t syncpoints = 0;
	const uint8_t sp[8] = {0x4E, 0x4B, 0xE4, 0xAD, 0xEE, 0xCA, 0x45, 0x69};
	for (size_t i = 0; i + 8 <= out.size(); i++)
		if (std::memcmp(out.data() + i, sp, 8) == 0) syncpoints++;
	CHECK(syncpoints == 5);
	CHECK(splitCommandLine("-vf \"scale=1:2\" -f  mp4") == std::vector<std::string>({"-vf", "scale=1:2", "-f", "mp4"}));
	CHECK(EncoderViewModel::extensionOf("-c:v ffv1 -f matroska") == "mkv" && EncoderViewModel::extensionOf("-f mp4") == "mp4");
	/* how far it is, in Chimera's words: counts with their thousands marked, the time left once a speed is known */
	CHECK(EncoderViewModel::progressText(1234, 5000, 59.6) == "frame 1,234 / 5,000   60 fps   about 1m 3s remaining");
	CHECK(EncoderViewModel::progressText(5, 10, 0) == "frame 5 / 10   0 fps");
	CHECK(EncoderViewModel::progressText(100, 222100, 60) == "frame 100 / 222,100   60 fps   about 1h 1m remaining");
	CHECK(EncoderViewModel::progressText(9, 10, 2) == "frame 9 / 10   2 fps   about 0s remaining");
}

/* Chimera's idle eye: nothing drawn without the mark; with it, the faint
 * mark, its eye sliding towards the pointer, a blink now and then, and no
 * new picture while nothing changes */
void idleEye()
{
	ManualDispatcher d;
	IdleEyeViewModel eye(d);
	/* a day of the year with no snow, whatever today is */
	int day = 100;
	eye.dayOfYear = [&day] { return day; };
	CHECK(!eye.tick(0) && eye.drawn.get() == 0);
	/* a slab left of the eye's box, and a block inside it */
	std::vector<uint32_t> art(160 * 160, 0);
	for (int y = 70; y < 90; y++)
		for (int x = 0; x < 160; x++)
			if ((x >= 10 && x < 30) || (x >= 70 && x < 90)) art[static_cast<size_t>(y) * 160 + x] = 0xFFFFFFFFu;
	eye.setMark(160, art);
	CHECK(eye.tick(0) && eye.drawn.get() == 1);
	/* where the eye's block is lit, across the screen */
	auto eyeAt = [&] {
		Picture::Frame f;
		eye.eye.takeIfNewer(0, f);
		double sum = 0, weight = 0;
		for (int y = 0; y < f.height; y++)
			for (int x = 200; x < 300 && x < f.width; x++)
			{
				const double level = f.pixels[static_cast<size_t>(y) * f.width + x] & 0xFF;
				sum += level * x;
				weight += level;
			}
		return weight > 0 ? sum / weight : -1.0;
	};
	Picture::Frame first;
	CHECK(eye.eye.takeIfNewer(0, first) && first.width == 480 && first.height == 360);
	/* faint: no pixel brighter than a tenth and a bit */
	uint32_t brightest = 0;
	for (uint32_t p : first.pixels) brightest = std::max(brightest, p & 0xFF);
	CHECK(brightest > 0 && brightest <= 30);
	const double looking = eyeAt();
	for (int i = 0; i < 40; i++) eye.tick(1);
	CHECK(looking > 0 && eyeAt() > looking + 10);
	/* settled and still: far fewer pictures than ticks */
	const int64_t before = eye.drawn.get();
	for (int i = 0; i < 60; i++) eye.tick(1);
	CHECK(eye.drawn.get() - before < 30);
	/* a blink within the first seconds */
	float lowest = 1.0f;
	for (int i = 0; i < 600; i++)
	{
		eye.tick(1);
		lowest = std::min(lowest, eye.lid());
	}
	CHECK(lowest < 0.2f);
	/* Chimera's Snowy null core: the week of Christmas at first, days 354 to 360 */
	CHECK(eye.snowWhen.get() == 2 && !eye.snowing());
	day = 354;
	CHECK(eye.snowing());
	day = 361;
	CHECK(!eye.snowing());
	eye.snowWhen.set(1);
	/* 256 x 192, grey, at once and then every tenth turn */
	const int64_t drawnBefore = eye.drawn.get();
	CHECK(eye.tick(0));
	Picture::Frame snow;
	CHECK(eye.eye.takeIfNewer(0, snow) && snow.width == 256 && snow.height == 192);
	int news = 0;
	for (int i = 0; i < 30; i++) news += eye.tick(0) ? 1 : 0;
	CHECK(news == 3 && eye.drawn.get() == drawnBefore + 4);
	auto stats = [&] {
		Picture::Frame f;
		eye.eye.takeIfNewer(0, f);
		bool grey = true;
		double sum = 0;
		uint32_t top = 0;
		for (uint32_t p : f.pixels)
		{
			const uint32_t r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
			grey = grey && r == g && g == b;
			sum += b;
			top = std::max(top, b);
		}
		return std::make_tuple(grey, f.pixels.empty() ? 0.0 : sum / f.pixels.size(), top);
	};
	const auto [grey, mean, top] = stats();
	/* bias -2: each byte raised to 100, nearly all black */
	CHECK(grey && mean < 5 && top > 0);
	/* bias 0 and half the brightness: an even spread up to half white */
	eye.snowBias.set(0.0);
	eye.snowIntensity.set(0.5);
	for (int i = 0; i < 10; i++) eye.tick(0);
	const auto [grey2, mean2, top2] = stats();
	CHECK(grey2 && mean2 > 55 && mean2 < 72 && top2 <= 128 && top2 >= 120);
	/* never: the eye again */
	eye.snowWhen.set(0);
	CHECK(eye.tick(0));
	Picture::Frame back;
	CHECK(eye.eye.takeIfNewer(0, back) && back.width == 480);
}

/* Chimera's Firmware window: a group a core (the emulators first), a line a
 * declaration in Chimera's words, Show, many releases of one id shown only
 * when on hand, what a line says in full, Set File (a pinned dump kept
 * under its own hash), Clear, and Scan Folder (a folder that answers
 * becomes the firmware folder when the one named is not there) */
bool firmwareWindow(const char *package, const char *slotsPackage, const char *biosPackage, const char *gamePackage)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(slotsPackage, ec) == 0 || ec || fs::file_size(biosPackage, ec) == 0 || ec)
	{
		std::printf("SKIP the Firmware window: no slots or bios package was made\n");
		return false;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-firmware-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "Cores");
	fs::create_directories(dir / "Firmware");
	fs::copy_file(package, dir / "Cores" / "synth-box.chimeraCore");
	fs::copy_file(slotsPackage, dir / "Cores" / "synth-slots.chimeraCore");
	fs::copy_file(biosPackage, dir / "Cores" / "synth-bios.chimeraCore");
	fs::copy_file(gamePackage, dir / "Cores" / "synth-game.chimeraCore");
	ManualDispatcher d;
	CoresViewModel cores(d);
	std::string error;
	cores.set("coresFolder", (dir / "Cores").string(), error);
	cores.set("firmwareFolder", (dir / "Firmware").string(), error);
	/* a Windows folder that came through a file URL with its slash kept, as
	 * the folder dialogs once wrote one and a setting may still hold */
	{
		CoresViewModel fromUrl(d);
		fromUrl.set("coresFolder", std::string("/C:/Users/someone/chimera/Cores"), error);
		fromUrl.set("firmwareFolder", std::string("/D:\\Firmware"), error);
		CHECK(fromUrl.coresFolder.get() == "C:/Users/someone/chimera/Cores" && fromUrl.firmwareFolder.get() == "D:\\Firmware");
		fromUrl.set("coresFolder", std::string("/home/someone/Cores"), error);
		CHECK(fromUrl.coresFolder.get() == "/home/someone/Cores");
	}
	FirmwareViewModel fw(d, cores);
	RowModel &lines = *fw.rowLists()[0].model;
	auto text = [&](int64_t r, int32_t c) {
		std::string t;
		fromValue(lines.cell(r, c), t);
		return t;
	};
	auto mark = [&](int64_t r) {
		int64_t m = -1;
		fromValue(lines.cell(r, 3), m);
		return m;
	};
	auto lineOf = [&](const std::string &firmware, const std::string &release) {
		for (int64_t r = 0; r < lines.rowCount(); r++)
			if (text(r, 4) == firmware && (release.empty() || text(r, 5) == release)) return r;
		return int64_t{-1};
	};
	auto coresListed = [&] {
		std::string out;
		for (int64_t r = 0; r < lines.rowCount(); r++)
			if (out.empty() || out.substr(out.rfind('|', out.size() - 2) + 1) != text(r, 0) + "|") out += text(r, 0) + "|";
		return out;
	};
	CHECK(fw.run("refresh", {}, error).has_value());
	/* the emulators first, each by name, then the game cores */
	CHECK(coresListed() == "Synth|Synth Bios|Synth Slots|Synth Game|");
	CHECK(text(0, 2) == "none" && text(0, 4) == "(needs no firmware)" && text(0, 1) == "needs no firmware");
	/* ten releases of one firmware: none on hand, so one line says so */
	const int64_t more = lineOf("… 10 more releases of Synth BIOS not on hand; tick \"Show every release\" to see them", "");
	CHECK(more >= 0 && text(more, 2) == "more" && text(more, 0) == "Synth Bios" &&
		  text(more, 1) == "Synth BIOS · 0 of 10 dumps on hand · any one satisfies a project that chooses it");
	CHECK(text(more, 11) == "Synth Bios  ·  " + text(more, 1));
	fw.showAll.set(true);
	CHECK(lineOf("Synth BIOS", "v01") >= 0 && lineOf("Synth BIOS", "v10") >= 0 && text(lineOf("Synth BIOS", "v03"), 6) == "AE71FDD6" &&
		  text(lineOf("Synth BIOS", "v03"), 9) == "not found" && mark(lineOf("Synth BIOS", "v03")) == 3);
	fw.showAll.set(false);
	/* a release in the firmware folder: shown, found by its hash */
	std::ofstream(dir / "Firmware" / "rel03.bin") << "bios rel 03";
	fw.run("refresh", {}, error);
	{
		const int64_t v3 = lineOf("Synth BIOS", "v03");
		CHECK(v3 >= 0 && lineOf("Synth BIOS", "v04") < 0 && text(v3, 9) == "found, hash matches" && text(v3, 8) == "Firmware folder" &&
			  text(v3, 7) == "rel03.bin" && mark(v3) == 0 && text(v3, 1).find("1 of 10 dumps on hand") != std::string::npos);
		CHECK(lineOf("… 9 more releases of Synth BIOS not on hand; tick \"Show every release\" to see them", "") >= 0);
	}
	/* Chimera's Find box, folding and Open Folder (issue 368) */
	{
		fw.set("find", std::string("REL03"), error);
		CHECK(coresListed() == "Synth Bios|" && lineOf("Synth BIOS", "v03") >= 0 && lines.rowCount() == 1);
		fw.set("find", std::string("board b"), error);
		CHECK(coresListed() == "Synth Slots|" && lineOf("Board B BIOS", "") >= 0);
		fw.set("find", std::string("nothing like this"), error);
		CHECK(lines.rowCount() == 0);
		fw.set("find", std::string(""), error);
		CHECK(coresListed() == "Synth|Synth Bios|Synth Slots|Synth Game|");
		/* a core folded to one line, and opened again by a line of it */
		CHECK(fw.run("collapse", {std::string("Synth Bios")}, error).has_value());
		const int64_t folded = lineOf("+ Synth Bios: 10 files", "double-click or + to show");
		CHECK(folded >= 0 && text(folded, 2) == "folded" && lineOf("Synth BIOS", "v03") < 0);
		CHECK(fw.run("expand", {folded}, error).has_value() && lineOf("Synth BIOS", "v03") >= 0);
		/* all of them, a core with no firmware left as it is */
		CHECK(fw.run("collapseAll", {}, error).has_value());
		{
			std::string folds;
			for (int64_t r = 0; r < lines.rowCount(); r++) folds += text(r, 4) + "|";
			CHECK(folds == "(needs no firmware)|+ Synth Bios: 10 files|+ Synth Slots: 2 files|+ Synth Game: 1 file|");
		}
		CHECK(fw.run("expandAll", {}, error).has_value() && lineOf("Board B BIOS", "") >= 0);
		/* Open Folder: the folder of the file found; none for a line with no file */
		std::string folder;
		CHECK(fromValue(fw.run("folderOf", {lineOf("Synth BIOS", "v03")}, error).value_or(Value()), folder) &&
			fs::equivalent(folder, dir / "Firmware"));
		CHECK(fromValue(fw.run("folderOf", {lineOf("Board B BIOS", "")}, error).value_or(Value()), folder) && folder.empty() &&
			fw.status.get() == "No file was found for Board B BIOS.");
	}
	/* one in a sub-folder of the firmware folder: found, and in the Firmware folder, as Chimera's (chimera#359) */
	fs::create_directories(dir / "Firmware" / "Synth" / "Bios");
	std::ofstream(dir / "Firmware" / "Synth" / "Bios" / "rel05.bin") << "bios rel 05";
	fw.run("refresh", {}, error);
	{
		const int64_t v5 = lineOf("Synth BIOS", "v05");
		CHECK(v5 >= 0 && text(v5, 9) == "found, hash matches" && text(v5, 8) == "Firmware folder" && text(v5, 7) == "rel05.bin");
	}
	fs::remove_all(dir / "Firmware" / "Synth");
	fw.run("refresh", {}, error);
	/* a declaration with no hash, needed for one board: what it says in
	 * full; the other entry of its id is a line of its own, by its label */
	const int64_t boardB = lineOf("Board B BIOS", "");
	CHECK(boardB >= 0 && text(boardB, 5) == "when board = b and not diskSpeed = 4" && text(boardB, 6) == "(any)" && text(boardB, 9) == "not found");
	CHECK(lineOf("Board B BIOS", "fast disks") >= 0);
	fw.picked.set(boardB);
	CHECK(fw.detail.get() == "Board B BIOS, 0 bytes\na file called boardb.bin, any bytes · needed when board = b and not diskSpeed = 4\nnothing yet" &&
		  fw.canSet.get() && !fw.canClear.get() && fw.pickTitle.get() == "Synth Slots: Board B BIOS");
	CHECK(!fw.run("setFile", {lineOf("Board B BIOS", ""), (dir / "none.bin").string()}, error) && error == (dir / "none.bin").string() + " is not a file");
	CHECK(!fw.run("setFile", {int64_t{0}, (dir / "none.bin").string()}, error) && error == "line 0 is not a firmware file");
	/* a file of the person's: chosen, found by size and name; Clear forgets it */
	std::ofstream(dir / "mine.bin") << "my board B bios";
	CHECK(fw.run("setFile", {lineOf("Board B BIOS", ""), (dir / "mine.bin").string()}, error).has_value());
	{
		const int64_t l = lineOf("Board B BIOS", "");
		CHECK(text(l, 8) == "chosen" && text(l, 9) == "found by size and name" && fw.picked.get() == l && fw.canClear.get() &&
			  fw.detail.get().find((dir / "mine.bin").string() + " is ") != std::string::npos);
		CHECK(fw.run("clearFile", {l}, error).has_value() && text(lineOf("Board B BIOS", ""), 9) == "not found");
	}
	/* a pinned release chosen: kept under its own hash; another size, another hash, a file gone */
	fw.showAll.set(true);
	fs::create_directories(dir / "x");
	std::ofstream(dir / "x" / "my05.bin") << "bios rel 05";
	CHECK(fw.run("setFile", {lineOf("Synth BIOS", "v05"), (dir / "x" / "my05.bin").string()}, error).has_value() &&
		  text(lineOf("Synth BIOS", "v05"), 9) == "found, hash matches" && text(lineOf("Synth BIOS", "v05"), 8) == "chosen");
	CHECK(cores.chosenFirmwareFor("Synth Bios", "bios#10558C2BC8A1F4DBAE702864F80B790774E0C89E") == (dir / "x" / "my05.bin").string() &&
		  cores.chosenFirmwareFor("Synth Bios", "bios").empty());
	std::ofstream(dir / "x" / "big.bin") << "a bios of another size";
	fw.run("setFile", {lineOf("Synth BIOS", "v06"), (dir / "x" / "big.bin").string()}, error);
	CHECK(text(lineOf("Synth BIOS", "v06"), 9) == "not the 11 bytes the core expects - used anyway" && mark(lineOf("Synth BIOS", "v06")) == 1);
	std::ofstream(dir / "x" / "odd.bin") << "bios rel ??";
	fw.run("setFile", {lineOf("Synth BIOS", "v07"), (dir / "x" / "odd.bin").string()}, error);
	CHECK(text(lineOf("Synth BIOS", "v07"), 9) == "right size, a dump the core has never seen - used anyway");
	fs::remove(dir / "x" / "odd.bin");
	fw.run("refresh", {}, error);
	CHECK(text(lineOf("Synth BIOS", "v07"), 9) == "chosen file is gone" && mark(lineOf("Synth BIOS", "v07")) == 2);
	/* Show: the game cores' files, or the emulators' */
	fw.shows.set(2);
	CHECK(coresListed() == "Synth Game|");
	fw.shows.set(1);
	CHECK(coresListed() == "Synth|Synth Bios|Synth Slots|");
	fw.shows.set(0);
	/* Scan Folder: what it answers is remembered; the folder becomes the firmware folder when the one named is not there */
	fs::create_directories(dir / "scan" / "deeper");
	std::ofstream(dir / "scan" / "deeper" / "boardb.bin") << "a board B BIOS, by its name";
	cores.set("firmwareFolder", (dir / "nowhere").string(), error);
	int64_t found = 0;
	CHECK(fromValue(fw.run("scanFolder", {(dir / "scan").string(), true}, error).value_or(Value()), found) && found == 1 &&
		  fw.status.get() == "Found 1 firmware file in " + (dir / "scan").string());
	CHECK(text(lineOf("Board B BIOS", ""), 9) == "found by name" && cores.firmwareFolder.get() == (dir / "scan").string());
	fs::remove_all(dir, ec);
	return true;
}

/* Chimera's Core Manager: a row a core (its versions together), the
 * emulators before the games, Show, a core's versions newest first and
 * what each says, one version or whole cores removed (only files in the
 * cores folder), and the systems they add up to */
/* A package made for other systems or CPUs (an aarch64 one on an x86-64
 * computer) is not offered by New Project (issue 549): with the synthetic
 * core beside a newer copy that runs everywhere but here, New Project lists
 * the core once, by the copy that runs, and the Core Manager still lists both */
bool elsewherePackages(const char *package)
{
	namespace fs = std::filesystem;
	const int before = failures;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-elsewhere-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "Cores");
	const fs::path good = dir / "Cores" / "synth-box.chimeraCore", elsewhere = dir / "Cores" / "synth-box-elsewhere.chimeraCore";
	fs::copy_file(package, good);
	/* the copy: its runsOn every one of the six but this Chimera's own */
	{
		const std::string here = ce_host_platform();
		std::string list;
		for (const char *p : {"windows-x86_64", "windows-aarch64", "linux-x86_64", "linux-aarch64", "macos-x86_64", "macos-aarch64"})
			if (here != p) list += std::string(list.empty() ? "" : ", ") + "\"" + p + "\"";
		mz_zip_archive in{}, out{};
		CHECK(mz_zip_reader_init_file(&in, package, 0));
		CHECK(mz_zip_writer_init_file(&out, elsewhere.string().c_str(), 0));
		for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&in); i++)
		{
			char name[512];
			mz_zip_reader_get_filename(&in, i, name, sizeof name);
			size_t size = 0;
			void *data = mz_zip_reader_extract_to_heap(&in, i, &size, 0);
			std::string body(static_cast<const char *>(data), size);
			mz_free(data);
			if (std::string(name) == "waterbox.config")
			{
				const size_t at = body.find("\"runsOn\""), open = body.find('[', at), close = body.find(']', open);
				CHECK(at != std::string::npos && open != std::string::npos && close != std::string::npos);
				if (close != std::string::npos) body = body.substr(0, open + 1) + list + body.substr(close);
			}
			CHECK(mz_zip_writer_add_mem(&out, name, body.data(), body.size(), MZ_DEFAULT_COMPRESSION));
		}
		mz_zip_writer_finalize_archive(&out);
		mz_zip_writer_end(&out);
		mz_zip_reader_end(&in);
	}
	/* the copy is the newer: it would be the core's package if it ran here */
	fs::last_write_time(good, fs::last_write_time(elsewhere) - std::chrono::hours(1));
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	CoresViewModel cores(d);
	std::string error;
	cores.set("coresFolder", (dir / "Cores").string(), error);
	int runs = 0, refused = 0;
	for (const auto &p : cores.packages()) (p.runsHere ? runs : refused)++;
	CHECK(runs == 1 && refused == 1);
	const auto inst = cores.installed();
	CHECK(inst.size() == 1 && inst[0].first == "Synth" && fs::path(inst[0].second).filename() == "synth-box.chimeraCore");
	NewProjectViewModel wizard(d, session, cores);
	CHECK(wizard.coreNames.get() == "Synth");
	CHECK(wizard.coreLines.get().find('\n') == std::string::npos && !wizard.coreLines.get().empty());
	std::error_code ec;
	fs::remove_all(dir, ec);
	return failures == before;
}

bool coreManager(const char *package, const char *slotsPackage, const char *gamePackage)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(slotsPackage, ec) == 0 || ec || fs::file_size(gamePackage, ec) == 0 || ec)
	{
		std::printf("SKIP the Core Manager: no slots or game package was made\n");
		return false;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-coremanager-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "Cores");
	fs::copy_file(package, dir / "Cores" / "synth-box.chimeraCore");
	fs::copy_file(package, dir / "Cores" / "synth-box-older.chimeraCore");
	fs::last_write_time(dir / "Cores" / "synth-box-older.chimeraCore", fs::last_write_time(dir / "Cores" / "synth-box.chimeraCore") - std::chrono::hours(1));
	fs::copy_file(slotsPackage, dir / "Cores" / "synth-slots.chimeraCore");
	fs::copy_file(gamePackage, dir / "Cores" / "synth-game.chimeraCore");
	ManualDispatcher d;
	CoresViewModel cores(d);
	std::string error;
	/* an empty folder first: said so, and not said any longer once the
	 * folder looked at has cores (issue 505) */
	fs::create_directories(dir / "Empty", ec);
	cores.set("coresFolder", (dir / "Empty").string(), error);
	CHECK(cores.managerStatus.get() == "There are no cores in this folder yet.");
	cores.set("coresFolder", (dir / "Cores").string(), error);
	CHECK(cores.managerStatus.get() == "");
	RowModel *manager = nullptr;
	for (const auto &r : cores.rowLists())
		if (r.name == "manager") manager = r.model;
	CHECK(manager != nullptr);
	if (manager == nullptr) return false;
	auto text = [&](int64_t r, int32_t c) {
		std::string t;
		fromValue(manager->cell(r, c), t);
		return t;
	};
	auto listed = [&] {
		std::string out;
		for (int64_t r = 0; r < manager->rowCount(); r++) out += text(r, 0) + "|";
		return out;
	};
	/* a row a core, the emulators first, each by name; then the games */
	CHECK(listed() == "Synth|Synth Slots|Synth Game|");
	CHECK(text(0, 1) == "Emulator" && text(2, 1) == "Game" && text(0, 2) == "Synthetic Witness" && text(1, 2).find(", ") != std::string::npos);
	CHECK(text(0, 3).find("  (+1 more)") != std::string::npos && text(0, 4).find(" KB") != std::string::npos);
	CHECK(cores.managerHeader.get() == "Cores folder: " + (dir / "Cores").string() + "   (3 cores)\n"
		"Chimera downloads nothing. Get a core's package (.chimeraCore) from its project, or build it, and put it in this folder.");
	/* Show: the games, or the emulators */
	cores.shows.set(2);
	CHECK(listed() == "Synth Game|");
	cores.shows.set(1);
	CHECK(listed() == "Synth|Synth Slots|");
	cores.shows.set(0);
	/* a core's versions, newest first, and what one says */
	json::Json versions;
	std::string got;
	CHECK(fromValue(cores.run("versionsOf", {std::string("Synth")}, error).value_or(Value()), got) && json::parse(got, versions, error) &&
		  versions.items.size() == 2 && versions.items[0].find("path")->text == (dir / "Cores" / "synth-box.chimeraCore").string());
	CHECK(fromValue(cores.run("versionDetail", {(dir / "Cores" / "synth-box.chimeraCore").string()}, error).value_or(Value()), got) &&
		  got.rfind((dir / "Cores" / "synth-box.chimeraCore").string(), 0) == 0 && got.find("This package states no licence.") != std::string::npos);
	/* one version removed; one not in the cores folder is not the manager's */
	fs::copy_file(package, dir / "elsewhere.chimeraCore");
	cores.run("removeVersion", {(dir / "elsewhere.chimeraCore").string()}, error);
	CHECK(cores.managerStatus.get() == "elsewhere.chimeraCore is not in the cores folder, so it is not the manager's to delete. It is at " +
		  (dir / "elsewhere.chimeraCore").string() + "." && fs::exists(dir / "elsewhere.chimeraCore"));
	cores.run("removeVersion", {(dir / "Cores" / "synth-box-older.chimeraCore").string()}, error);
	CHECK(cores.managerStatus.get() == "Removed synth-box-older.chimeraCore." && !fs::exists(dir / "Cores" / "synth-box-older.chimeraCore") &&
		  text(0, 3).find("(+") == std::string::npos);
	/* the systems they add up to, by name, each with the cores that run it */
	CHECK(fromValue(cores.run("supportedSystems", {}, error).value_or(Value()), got) &&
		  got.find("{\"name\": \"Synthetic Witness\", \"id\": \"Synth\", \"cores\": \"Synth, Synth Game, Synth Slots\", \"installed\": true}") != std::string::npos);
	/* whole cores removed */
	CHECK(cores.run("removeCores", {std::string("[\"Synth Slots\", \"Synth Game\"]")}, error) == Value(int64_t{2}) &&
		  cores.managerStatus.get() == "Removed 2 packages." && listed() == "Synth|");
	cores.run("refreshList", {}, error);
	CHECK(cores.managerStatus.get() == "1 core in " + (dir / "Cores").string() + ".");
	/* Open Cores Folder makes a cores folder that is not there yet (issue 537:
	 * a Mac's, in Application Support, could not be opened) */
	const fs::path fresh = dir / "Not yet" / "Cores";
	cores.coresFolder.set(fresh.string());
	CHECK(fromValue(cores.run("makeCoresFolder", {}, error).value_or(Value()), got) && got == fresh.string() && fs::is_directory(fresh));
	/* and one that cannot be made says so: a file is where the folder would be */
	fs::create_directories(dir / "blocked", ec);
	{ std::ofstream(dir / "blocked" / "file") << "x"; }
	cores.coresFolder.set((dir / "blocked" / "file" / "Cores").string());
	CHECK(fromValue(cores.run("makeCoresFolder", {}, error).value_or(Value()), got) && got.empty() &&
		  cores.managerStatus.get() == (dir / "blocked" / "file" / "Cores").string() + " could not be opened");
	fs::remove_all(dir, ec);
	return true;
}

/* a core that declares no virtual size has square pixels: its picture is shown
 * at its own shape, not at the shape of the largest picture it has room for
 * (a Flash game was drawn too wide); one that declares one is shown at that */
/* A controller wider than the 64 buttons one number carries (issue 411:
 * Ruffle's keyboard is 103 buttons, Mednafen's controllers 594). A key bound
 * to a button past the 64th is recorded into the movie, the piano roll shows
 * its cell and edits it, the movie's line has it, and a script's hold and
 * autohold reach it, as for any other button. All of it stopped at the 64th. */
/* Every marker's frame is kept in the greenzone, whatever its period, while
 * the setting is on (owner, 2026-11-08): with the greenzone storing every
 * 20th frame and a marker at 33 that keeps no state of its own, a seek back
 * to 33 replays from 33's own state with the setting on, and from 20's with
 * it off */
bool markerFrames(const char *package, const char *rom)
{
	const int before = failures;
	int64_t replayed[2] = {-1, -1};
	for (int on = 0; on < 2; on++)
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		PianoRollViewModel roll(d, inputs, session);
		std::string error;
		session.markerFramesInGreenzone.set(on == 1);
		roll.markersKeepStates.set(false);
		openGame(session, package, std::string(rom), error);
		CHECK(d.until([&] { return session.isOpen.get(); }, 60));
		/* after the open: a project opens on its own period (1 when it has none) */
		session.greenzonePeriod.set(20);
		d.until([] { return false; }, 0.1);
		CHECK(roll.run("addMarker", {int64_t{33}, std::string("kept")}, error).has_value());
		for (int i = 0; i < 60; i++) session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == 60; }, 30));
		/* the frames the machine runs for the seek, counted by the engine's frame watch (a seek goes
		 * at once to the state it restores and plays the rest, so the session's own count of the
		 * seek is the first part only) */
		static std::atomic<int64_t> played{0};
		session.onMachineWait([&](ce_session *s) {
			if (s != nullptr) ce_session_add_frame_watch(s, [](void *, ce_session *) { played.fetch_add(1); }, nullptr);
		});
		played.store(0);
		session.run("seek", {int64_t{34}}, error);
		CHECK(d.until([&] { return session.frame.get() == 34; }, 30));
		d.until([] { return false; }, 0.1);
		replayed[on] = played.load();
		std::printf("marker frames %s: a seek to 34 replayed %lld frames\n", on ? "kept" : "not kept", static_cast<long long>(replayed[on]));
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	CHECK(replayed[0] >= 10 && replayed[1] >= 0 && replayed[1] <= 2);   /* measured: 14 and 1 */
	return failures == before;
}

/* With the greenzone off, the states a person chose to keep are the places an
 * edit or a seek goes back to (owner, 2026-11-27, issue 660): a marker that
 * keeps its state, and a branch whose input up to its frame is the movie's.
 * A seek replays from the nearest of them at or before the target, else from
 * frame 0; a branch the movie has since left behind is not one of them. */
bool greenzoneOffRewind(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const int before = failures;
	std::error_code ec;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-off-rewind-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	std::string error;
	session.cacheFolder.set((dir / "cache").string());
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	const fs::path projectFile = dir / "walker.chimeraProject";
	CHECK(session.run("saveProject", {projectFile.string()}, error).has_value());
	CHECK(d.until([&] { return session.hasProject.get() && session.projectPath.get() == projectFile.string(); }, 20));
	CHECK(roll.run("fill", {int64_t{300}}, error).has_value());
	CHECK(d.until([&] { return roll.frameCount.get() >= 300; }, 20));
	session.greenzonePeriod.set(0);
	d.until([] { return false; }, 0.2);
	/* the frames the machine runs, counted by the engine's frame watch */
	static std::atomic<int64_t> played{0};
	session.onMachineWait([&](ce_session *s) {
		if (s != nullptr) ce_session_add_frame_watch(s, [](void *, ce_session *) { played.fetch_add(1); }, nullptr);
	});
	auto held = [&](int64_t frame) {
		int64_t at = -2;
		session.onMachineWait([&](ce_session *s) { if (s != nullptr) at = ce_session_greenzone_nearest(s, frame); });
		return at;
	};
	auto seekTo = [&](int64_t frame) {
		std::printf("  off-rewind: going to %lld, the nearest state before it is %lld\n", static_cast<long long>(frame), static_cast<long long>(held(frame - 1)));
		played.store(0);
		CHECK(session.run("seek", {frame}, error).has_value());
		CHECK(d.until([&] { return session.frame.get() == frame && session.seekingTo.get() == -1; }, 30));
		d.until([] { return false; }, 0.1);
		std::printf("  off-rewind: reached %lld, the machine ran %lld frames (%s)\n", static_cast<long long>(frame), static_cast<long long>(played.load()), session.status.get().c_str());
		return played.load();
	};
	/* a marker that keeps its state: played past once, it is where a seek back goes */
	roll.markersKeepStates.set(true);
	CHECK(roll.run("addMarker", {int64_t{40}, std::string("kept")}, error).has_value());
	seekTo(120);
	const int64_t fromMarker = seekTo(60);
	/* a branch made at 80: a seek back to 100 goes from it, not from the marker at 40 */
	seekTo(80);
	CHECK(branches.run("create", {std::string("ok")}, error).has_value());
	CHECK(d.until([&] { return branches.made.get() == 1; }, 30));
	d.until([] { return false; }, 0.3);
	seekTo(150);
	const int64_t fromBranch = seekTo(100);
	/* an edit before the branch's frame: it is no longer the movie's, and the
	 * seek goes from the Last input marker the edit made, at 52 (the engine
	 * dropped the branch's state at the edit) */
	CHECK(roll.run("paint", {int64_t{50}, int64_t{52}, int64_t{3}, true}, error).has_value());
	d.until([] { return false; }, 0.2);
	seekTo(150);
	const int64_t afterEdit = seekTo(100);
	/* and offered again, the greenzone turned on and off, it is still not used: its input is not the movie's */
	session.greenzonePeriod.set(1);
	d.until([] { return false; }, 0.2);
	session.greenzonePeriod.set(0);
	d.until([] { return false; }, 0.2);
	seekTo(150);
	const int64_t again = seekTo(100);
	std::printf("greenzone off: a seek back replayed %lld frames from a marker, %lld from a branch, %lld and %lld from the marker once the branch was left behind\n",
		static_cast<long long>(fromMarker), static_cast<long long>(fromBranch), static_cast<long long>(afterEdit),
		static_cast<long long>(again));
	CHECK(fromMarker >= 15 && fromMarker <= 25);    /* 60 - 40, not 60 */
	CHECK(fromBranch >= 15 && fromBranch <= 25);    /* 100 - 80, not 60 */
	CHECK(afterEdit >= 40 && afterEdit <= 56);      /* 100 - 52: from the Last input marker the edit made, not from 80 */
	CHECK(again >= 40 && again <= 56);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	fs::remove_all(dir, ec);
	return failures == before;
}

/* The RAM after these rows on a machine started for it: no project cache, the
 * greenzone off and every frame stepped from frame 0, so no stored state can
 * stand in for a frame. What the core was really given shows in it. A process
 * holds one machine, so the machine compared with it is closed first. */
std::vector<uint8_t> ramOfRows(const char *package, const char *rom, const std::vector<Buttons> &rows)
{
	/* the same rows give the same machine: each is started once */
	static std::map<std::string, std::vector<uint8_t>> known;
	std::string key = std::string(package) + "\n" + rom + "\n";
	for (const Buttons &b : rows) key += std::to_string(b.low()) + ",";
	if (const auto it = known.find(key); it != known.end()) return it->second;
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	session.greenzonePeriod.set(0);
	inputs.resize(static_cast<int64_t>(rows.size()));
	for (size_t f = 0; f < rows.size(); f++) inputs.set(static_cast<int64_t>(f), rows[f]);
	session.edited(0);
	for (size_t f = 0; f < rows.size(); f++) session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == static_cast<int64_t>(rows.size()); }, 60));
	CHECK(inputs.size() == static_cast<int64_t>(rows.size()));
	return known[key] = session.readDomain("RAM");
}

/* A core whose memory must be at a fixed address (the synthetic core linked
 * at 0x10000000), that memory held by something else in the process: the
 * project does not open, the status says what holds the memory, and Chimera
 * offers to start again with it kept. Started again, it is given the options
 * it was started with, the project and the core; declined, nothing starts.
 * The memory let go, the project opens and nothing is offered
 * (docs/fixed-addresses.md, user-decided 2026-12-08). */
bool heldMemory(const char *package, const char *rom)
{
	const int before = failures;
	namespace fs = std::filesystem;
	if (fs::file_size(package) == 0)
	{
		std::printf("heldMemory: SKIP, no package of a core linked low (tests/synth/build-package.sh)\n");
		return true;
	}
#ifdef _WIN32
	/* (Windows: tried through chimera-run and the window in the Windows VM,
	 * docs/fixed-addresses.md; this test holds the memory with Linux's mmap) */
	std::printf("heldMemory: SKIP on Windows\n");
	return true;
#else
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-held-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	/* a page of the core's memory, held as a heap or a driver's mapping would */
	const uintptr_t at = 0x10100000u, size = 0x10000u;
	void *p = mmap(reinterpret_cast<void *>(at), size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | 0x100000 /* MAP_FIXED_NOREPLACE */, -1, 0);
	const bool held = p == reinterpret_cast<void *>(at);
	CHECK(held);
	const fs::path project = dir / "walker.chimeraProject";
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		uint64_t gotStart = 0, gotSize = 0;
		std::vector<std::string> gotArgs;
		int launched = 0;
		session.setRestartLauncher([&](uint64_t s, uint64_t z, const std::vector<std::string> &args, std::string &) {
			gotStart = s;
			gotSize = z;
			gotArgs = args;
			launched++;
			return true;
		});
		SessionViewModel::setRestartArguments({"--config", (dir / "settings.json").string()});
		std::string error;
		int64_t failed = session.openFailures.get();
		openGame(session, package, (dir / "walker.testrom").string(), error, project);
		CHECK(d.until([&] { return session.openFailures.get() > failed; }, 60));
		CHECK(!session.isOpen.get());
		CHECK(session.restartOffered.get());
		const std::string said = session.status.get();
		CHECK(said.find("0x10000000") != std::string::npos && said.find("0x10100000") != std::string::npos);
		std::printf("  held: \"%s\"\n", said.c_str());
		/* started again: the options, the project and its core */
		const std::optional<Value> started = session.run("restartKeepingMemory", {}, error);
		CHECK(started && std::get<bool>(*started));
		CHECK(launched == 1 && gotStart == 0x10000000u && gotSize > 0 && gotStart + gotSize < 0x7ffe0000u);
		const std::vector<std::string> want{"--config", (dir / "settings.json").string(), "--project", project.string(), "--core", package};
		CHECK(gotArgs == want);
		CHECK(!session.restartOffered.get());
		/* not offered twice for one open */
		CHECK(!session.run("restartKeepingMemory", {}, error).has_value() || launched == 1);
		/* declined: nothing starts */
		failed = session.openFailures.get();
		session.run("openProject", {project.string(), std::string(package)}, error);
		CHECK(d.until([&] { return session.openFailures.get() > failed; }, 60));
		CHECK(session.restartOffered.get());
		session.run("declineRestart", {}, error);
		CHECK(!session.restartOffered.get() && launched == 1);
		/* a start that did not happen says why */
		failed = session.openFailures.get();
		session.setRestartLauncher([](uint64_t, uint64_t, const std::vector<std::string> &, std::string &why) {
			why = "it could not";
			return false;
		});
		session.run("openProject", {project.string(), std::string(package)}, error);
		CHECK(d.until([&] { return session.openFailures.get() > failed; }, 60));
		const std::optional<Value> notStarted = session.run("restartKeepingMemory", {}, error);
		CHECK(notStarted && !std::get<bool>(*notStarted) && session.status.get() == "it could not");
	}
	munmap(reinterpret_cast<void *>(at), size);
	{
		/* let go: it opens, and nothing is offered */
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		std::string error;
		session.run("openProject", {project.string(), std::string(package)}, error);
		CHECK(d.until([&] { return session.isOpen.get(); }, 60));
		CHECK(!session.restartOffered.get());
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	removeTree(dir);
	return failures == before;
#endif
}

/* With Turbo seek off, a seek past the movie's end first goes to the nearest
 * stored state and plays from there. That first part adds no frame to the
 * movie: from a state at the very end it added an empty one, played without
 * what was held. The state at the end is loaded itself, and no frame is run
 * (owner, 2026-12-01). */
bool seekPastEndStart(const char *package, const char *rom)
{
	const int before = failures;
	namespace fs = std::filesystem;
	constexpr int64_t L = 5;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-past-end-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	/* rows played and the RAM they left, compared with a machine started for each once this one is closed */
	struct Played { std::string what; std::vector<Buttons> rows; std::vector<uint8_t> ram; };
	std::vector<Played> kept;
	std::vector<std::vector<Buttons>> twoMovies;
	{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	/* the seeks below are played ones: Turbo seek, on by default since issue 738, is turned off */
	session.turboSeek.set(false);
	LuaBridge lua;
	lua.add(session);
	std::vector<std::string> said;
	lua.onLog = [&](const std::string &l) { said.push_back(l); };
	lua.toScripts = [&session](const std::function<void()> &job) { return session.onMachineThreadWait(job); };
	lua.toWindow = [&session](const std::function<void()> &job) { return session.onWindowWait(job); };
	session.setScriptTurns([&lua] { lua.frameStart(); }, [&lua] { lua.frameDone(); });
	std::string error;
	session.cacheFolder.set((dir / "cache").string());
	openGame(session, package, (dir / "walker.testrom").string(), error, dir / "walker.chimeraProject");
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 60));
	const auto button = [&](const char *name) {
		return static_cast<size_t>(std::find(session.buttonNames().begin(), session.buttonNames().end(), name) - session.buttonNames().begin());
	};
	const size_t down = button("P1 Down"), a = button("P1 A");
	CHECK(down < session.buttonNames().size() && a < session.buttonNames().size());
	/* five rows, the first and the third without Down: the last row is not played as the first is */
	Buttons both, only;
	both.set(down);
	both.set(a);
	only.set(a);
	const std::vector<Buttons> movie{only, both, only, both, both};
	roll.markersKeepStates.set(false);
	session.markerFramesInGreenzone.set(false);
	static std::atomic<int64_t> ran{0}, told{0};
	session.onMachineWait([&](ce_session *s) {
		if (s != nullptr) ce_session_add_frame_watch(s, [](void *, ce_session *) { ran.fetch_add(1); }, nullptr);
	});
	const int hook = session.addMachineHooks([](ce_session *) { told.fetch_add(1); }, {});
	auto settle = [&](double seconds = 0.15) { d.until([] { return false; }, seconds); };
	auto nearest = [&](int64_t frame) {
		int64_t at = -2;
		session.onMachineWait([&](ce_session *s) { if (s != nullptr) at = ce_session_greenzone_nearest(s, frame); });
		return at;
	};
	/* the movie of five rows again, every state of it kept, the machine on a frame */
	auto begin = [&](int64_t at) {
		session.recordingMode.set(false);
		session.greenzonePeriod.set(1);
		settle(0.05);
		inputs.resize(L);
		for (int64_t f = 0; f < L; f++) inputs.set(f, movie[static_cast<size_t>(f)]);
		session.edited(0);
		session.run("seek", {int64_t{0}}, error);
		CHECK(d.until([&] { return session.frame.get() == 0 && session.seekingTo.get() == -1; }, 20));
		for (int64_t f = 0; f < L; f++) session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == L; }, 20));
		session.run("seek", {at}, error);
		CHECK(d.until([&] { return session.frame.get() == at && session.seekingTo.get() == -1 && !session.running.get(); }, 20));
		settle();
		CHECK(inputs.size() == L);
	};
	/* commands that reach the machine's thread together, so none of them can come a frame late */
	auto together = [&](const std::vector<std::pair<std::string, Args>> &commands) {
		std::promise<void> go;
		std::shared_future<void> gate = go.get_future().share();
		session.onMachine([gate](ce_session *) { gate.wait(); });
		for (const auto &[name, args] : commands) CHECK(session.run(name, args, error).has_value());
		go.set_value();
	};
	auto rowsNow = [&] {
		std::vector<Buttons> rows(static_cast<size_t>(inputs.size()));
		for (size_t f = 0; f < rows.size(); f++) rows[f] = inputs.at(static_cast<int64_t>(f));
		return rows;
	};
	auto keep = [&](const std::string &what, const std::vector<Buttons> &rows) { kept.push_back({what, rows, session.readDomain("RAM")}); };
	twoMovies = {movie, {both, both, both, both, both}};
	CHECK(lua.run(R"(turns = {}
event.onframeend(function() turns[#turns + 1] = emu.framecount() .. (joypad.getwithmovie()["P1 Down"] and "D" or ".") end))", "turns", error));
	auto turns = [&] {
		said.clear();
		CHECK(lua.run("print(table.concat(turns, ' ')) turns = {}", "said", error));
		return said.empty() ? std::string("none") : said.back();
	};

	auto pictureNow = [&] {
		Picture::Frame shown;
		session.screen.takeIfNewer(0, shown);
		return shown.pixels;
	};
	/* the first part alone: the seek, and a pause before the first frame it would play.
	 * One frame past the end, two, and more. The machine starts on frame 1, played
	 * without Down, and shows its picture. Where the engine keeps pictures, the one
	 * of the frame landed on comes up; otherwise the one on screen stays, until a
	 * frame is played */
	for (const bool pictures : {false, true})
		for (const int64_t target : {L + 1, L + 2, L + 8})
		{
			session.onMachineWait([&](ce_session *s) { ce_session_greenzone_pictures(s, pictures ? uint64_t{64} << 20 : 0, 0); });
			begin(L);
			const std::vector<uint32_t> atEnd = pictureNow();
			session.run("seek", {int64_t{1}}, error);
			CHECK(d.until([&] { return session.frame.get() == 1; }, 20));
			settle();
			const std::vector<uint32_t> atOne = pictureNow();
			CHECK(atEnd != atOne);
			CHECK(nearest(target - 1) == L);
			turns();
			ran = told = 0;
			together({{"seek", {target}}, {"pause", {}}});
			CHECK(d.until([&] { return session.frame.get() == L && session.seekingTo.get() == -1 && !session.running.get(); }, 20));
			settle();
			CHECK(inputs.size() == L && rowsNow() == movie);
			CHECK(session.frame.get() == L && session.greenEnd.get() >= L);
			CHECK(ran == 0 && session.lastSeekFrames.get() == 0);
			CHECK(told == 1);                          /* the memory tools, once */
			CHECK(turns() == "5D");                    /* the scripts' turn there, with the last row's input */
			CHECK(pictureNow() == (pictures ? atEnd : atOne));
			keep("on the state at the end", movie);
			session.run("frameAdvance", {}, error);
			CHECK(d.until([&] { return session.frame.get() == L + 1; }, 20));
			settle();
			CHECK(pictureNow() != atOne);
		}
	session.onMachineWait([&](ce_session *s) { ce_session_greenzone_pictures(s, 0, 0); });
	/* and a picture on screen that the engine did not draw (a branch's, loaded at
	 * frame 1 from frame 3) is not replaced by the engine's last one */
	{
		begin(1);
		const std::vector<uint32_t> atOne = pictureNow();
		CHECK(branches.run("create", {std::string("one")}, error).has_value());
		CHECK(d.until([&] { return branches.made.get() == 1; }, 30));
		settle(0.3);
		session.run("seek", {int64_t{3}}, error);
		CHECK(d.until([&] { return session.frame.get() == 3; }, 20));
		settle();
		CHECK(pictureNow() != atOne);
		CHECK(branches.run("load", {int64_t{0}}, error).has_value());
		CHECK(d.until([&] { return branches.loads.get() == 1 && session.frame.get() == 1; }, 30));
		settle();
		CHECK(branches.loadedFromState.get() && pictureNow() == atOne && nearest(L) == L);
		together({{"seek", {L + 8}}, {"pause", {}}});
		CHECK(d.until([&] { return session.frame.get() == L; }, 20));
		settle();
		CHECK(pictureNow() == atOne);
	}
	/* to the end exactly: the last row run again, for its picture, as before */
	begin(0);
	turns();
	ran = 0;
	CHECK(session.run("seek", {L}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == L; }, 20));
	settle();
	CHECK(ran == 1 && inputs.size() == L && turns() == "5D");
	keep("a seek to the end", movie);
	/* on the last state already: no jump, and none back */
	begin(L);
	ran = 0;
	together({{"seek", {L + 4}}, {"pause", {}}});
	settle();
	CHECK(session.frame.get() == L && ran == 0 && inputs.size() == L);

	/* played on from there, recording: the frames past the end take what is held, from the first */
	for (const char *how : {"key", "autohold"})
		for (const int64_t from : {int64_t{0}, int64_t{3}, L})
			for (const int64_t target : {L + 1, L + 2, L + 8})
			{
				begin(from);
				const bool key = std::string(how) == "key";
				if (key)
				{
					session.recordingMode.set(true);
					session.key("Down", true);
				}
				else CHECK(session.run("toggleAutohold", {std::string("P1 Down")}, error).has_value());
				settle();
				together({{"seek", {target}}, {"play", {}}});
				CHECK(d.until([&] { return session.frame.get() >= L + 3; }, 20));
				session.run("pause", {}, error);
				CHECK(d.until([&] { return !session.running.get(); }, 20));
				settle();
				session.key("Down", false);
				session.run("clearAutohold", {}, error);
				const std::vector<Buttons> rows = rowsNow();
				bool same = rows.size() >= static_cast<size_t>(L) + 3 && rows.size() == static_cast<size_t>(session.frame.get());
				for (size_t f = 0; same && f < rows.size(); f++) same = f < movie.size() ? rows[f] == movie[f] : rows[f].test(down) && !rows[f].test(a);
				if (!same) std::printf("  past the end: %s from %lld to %lld: the rows are wrong\n", how, static_cast<long long>(from), static_cast<long long>(target));
				CHECK(same);
				keep(std::string("played on from a seek past the end: ") + how, rows);
			}

	/* An edit not honoured yet, the states after it still listed: the engine
	 * drops them first, so the machine is the new movie's. Told of the edit
	 * only by the engine, it stays on the end; told by the window too, the
	 * edit's own turn then takes it back to the edit (no autoRestore). */
	for (const bool window : {false, true})
	{
		begin(0);
		std::vector<Buttons> edited = movie;
		edited[2] = both;
		std::promise<void> go;
		std::shared_future<void> gate = go.get_future().share();
		session.onMachine([gate](ce_session *) { gate.wait(); });
		session.run("seek", {L + 8}, error);
		session.run("pause", {}, error);
		inputs.set(2, both);
		if (window) session.edited(2);
		go.set_value();
		settle(0.5);
		const int64_t at = window ? 2 : L;
		CHECK(session.frame.get() == at && !session.running.get() && rowsNow() == edited);
		keep(window ? "an edit not honoured yet, the window's turn after it" : "an edit not honoured yet",
			{edited.begin(), edited.begin() + static_cast<std::ptrdiff_t>(at)});
	}
	/* and the same with the movie cut to three rows: to its new end */
	begin(0);
	{
		std::promise<void> go;
		std::shared_future<void> gate = go.get_future().share();
		session.onMachine([gate](ce_session *) { gate.wait(); });
		session.run("seek", {L + 8}, error);
		session.run("pause", {}, error);
		inputs.resize(3);
		session.edited(3);
		go.set_value();
		CHECK(d.until([&] { return session.frame.get() == 3 && !session.running.get(); }, 20));
		settle();
		CHECK(inputs.size() == 3);
		keep("a movie cut and not honoured yet", {only, both, only});
	}

	/* The greenzone off (issue 660), 60 frames: a marker's state or a branch's, at the end or
	 * before it, is what the seek starts from, and nothing is replayed up to it */
	constexpr int64_t Long = 60;
	auto off = [&](int64_t markerAt, int64_t branchAt) {
		session.recordingMode.set(false);
		inputs.resize(0);
		session.edited(0);
		settle();
		session.greenzonePeriod.set(0);
		settle();
		session.run("clearGreenzone", {}, error);
		inputs.resize(Long);
		session.edited(0);
		settle();
		session.onMachineWait([&](ce_session *s) {
			ce_session_greenzone_unpin_all(s);
			if (markerAt >= 0) ce_session_greenzone_pin(s, markerAt, 1);
		});
		const int64_t until = branchAt >= 0 ? branchAt : Long;
		for (int64_t f = session.frame.get(); f < until; f++) session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == until; }, 30));
		settle();
		if (branchAt >= 0)
		{
			const int64_t made = branches.made.get();
			CHECK(branches.run("create", {std::string("off")}, error).has_value());
			CHECK(d.until([&] { return branches.made.get() > made; }, 30));
			settle(0.4);
			session.onMachineWait([&](ce_session *s) { ce_session_greenzone_unpin_all(s); });
		}
		session.run("seek", {int64_t{0}}, error);
		CHECK(d.until([&] { return session.frame.get() == 0 && !session.running.get(); }, 30));
		settle();
	};
	struct Off { const char *what; int64_t marker, branch, lands, runs; };
	/* the branches made stay, so the one at the end comes last */
	for (const Off &o : {Off{"a marker at the end", Long, -1, Long, 0}, Off{"a marker before it", 40, -1, 41, 1},
			 Off{"a branch before it", -1, 40, 41, 1}, Off{"a branch at the end", -1, Long, Long, 0}})
		for (const int64_t target : {Long + 1, Long + 2, Long + 8})
		{
			off(o.marker, o.branch);
			const int64_t state = nearest(Long);
			/* the history itself holds frame 0 alone with a branch, so it is the branch's file that is used */
			int64_t inHistory = -1;
			session.onMachineWait([&](ce_session *s) { if (s != nullptr) inHistory = ce_session_greenzone_count(s); });
			if (o.branch >= 0) CHECK(inHistory == 1);
			ran = 0;
			together({{"seek", {target}}, {"pause", {}}});
			CHECK(d.until([&] { return session.frame.get() == o.lands && !session.running.get(); }, 30));
			settle();
			std::printf("greenzone off, %s (state at %lld), a seek to %lld: on %lld after %lld frames, the movie has %lld\n", o.what,
				static_cast<long long>(state), static_cast<long long>(target), static_cast<long long>(session.frame.get()),
				static_cast<long long>(ran.load()), static_cast<long long>(inputs.size()));
			CHECK(state == (o.marker >= 0 ? o.marker : o.branch));
			CHECK(session.frame.get() == o.lands && ran == o.runs && inputs.size() == Long);
		}
	session.removeMachineHooks(hook);
	session.setScriptTurns({}, {});
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	CHECK(ramOfRows(package, rom, twoMovies[0]) != ramOfRows(package, rom, twoMovies[1]));   /* the RAM tells movies apart */
	for (const Played &p : kept)
	{
		const bool same = p.ram == ramOfRows(package, rom, p.rows);
		if (!same) std::printf("  past the end: not the fresh machine's RAM: %s (%zu rows)\n", p.what.c_str(), p.rows.size());
		CHECK(same);
	}
	std::printf("past the end: %zu machines compared with fresh ones\n", kept.size());
	std::error_code ec;
	fs::remove_all(dir, ec);
	return failures == before;
}

/* A seek left to go past the movie's end adds the frames the movie does not
 * have from what is held, as playing does (issue 95; owner, 2026-12-01):
 * recording, everything held; not recording, autohold, autofire and the
 * Auto-hold columns. The frames the movie has are never changed, recording or
 * not. With Turbo seek the movie's frames go at once and the new ones one by
 * one, only the last drawn. A way back after an edit and a branch's load of
 * its own movie add nothing from what is held; a branch's Jump To, and a load
 * in the old control scheme, are seeks like any other (user-decided,
 * 2026-12-02). */
bool seekPastEndRows(const char *package, const char *rom)
{
	const int before = failures;
	const auto began = std::chrono::steady_clock::now();
	namespace fs = std::filesystem;
	constexpr int64_t L = 5, To = L + 8;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-past-end-rows-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	struct Played { std::string what; std::vector<Buttons> rows; std::vector<uint8_t> ram; };
	std::vector<Played> kept;
	size_t downAt = 0;
	{
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	LuaBridge lua;
	lua.add(session);
	std::vector<std::string> said;
	lua.onLog = [&](const std::string &l) { said.push_back(l); };
	lua.toScripts = [&session](const std::function<void()> &job) { return session.onMachineThreadWait(job); };
	lua.toWindow = [&session](const std::function<void()> &job) { return session.onWindowWait(job); };
	session.setScriptTurns([&lua] { lua.frameStart(); }, [&lua] { lua.frameDone(); });
	std::string error;
	session.cacheFolder.set((dir / "cache").string());
	openGame(session, package, (dir / "walker.testrom").string(), error, dir / "walker.chimeraProject");
	CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 60));
	const auto button = [&](const char *name) {
		return static_cast<size_t>(std::find(session.buttonNames().begin(), session.buttonNames().end(), name) - session.buttonNames().begin());
	};
	const size_t down = button("P1 Down"), a = button("P1 A");
	downAt = down;
	CHECK(down < session.buttonNames().size() && a < session.buttonNames().size());
	Buttons both, only, pressed;
	both.set(down);
	both.set(a);
	only.set(a);
	pressed.set(down);
	const std::vector<Buttons> movie{only, both, only, both, both};
	roll.markersKeepStates.set(false);
	session.markerFramesInGreenzone.set(false);
	session.autofireSkipsLag.set(false);
	/* a gamepad: SDL's virtual joystick, its first button bound to P1 Down as well as the key */
	std::string padButton;
	void *joy = nullptr;
#ifndef _WIN32
	VirtualPads pads;
	if (Gamepads probe; probe.available() && pads.find())
	{
		std::vector<std::string> held;
		probe.poll(held);
		const uint32_t id = pads.add("Chimera Past End Stick", 0, 4, 0);
		joy = id != 0 ? pads.open(id) : nullptr;
		probe.poll(held);
		const std::string prefix = padPrefix(probe, "Chimera Past End Stick");
		if (joy != nullptr && !prefix.empty()) padButton = prefix + "B1";
	}
#endif
	if (padButton.empty()) std::printf("SKIP the gamepad's part of seekPastEndRows: no SDL3 with virtual joysticks\n");
	{
		std::vector<std::string> texts = session.bindingTexts();
		texts.resize(session.buttonNames().size());
		texts[down] = "Down" + (padButton.empty() ? std::string() : "," + padButton);
		session.setBindingTexts(texts);
	}
	auto pad = [&](bool on) {
#ifndef _WIN32
		if (joy != nullptr) pads.setButton(joy, 0, on);
#else
		(void)on;
#endif
	};
	static std::atomic<int64_t> ran{0};
	session.onMachineWait([&](ce_session *s) {
		if (s != nullptr) ce_session_add_frame_watch(s, [](void *, ce_session *) { ran.fetch_add(1); }, nullptr);
	});
	auto settle = [&](double seconds = 0.15) { d.until([] { return false; }, seconds); };
	auto rowsNow = [&] {
		std::vector<Buttons> rows(static_cast<size_t>(inputs.size()));
		for (size_t f = 0; f < rows.size(); f++) rows[f] = inputs.at(static_cast<int64_t>(f));
		return rows;
	};
	auto text = [&](const std::vector<Buttons> &rows) {
		std::string t;
		for (const Buttons &b : rows) t += b.test(down) && b.test(a) ? 'B' : b.test(down) ? 'D' : b.test(a) ? 'A' : '.';
		return t;
	};
	auto keep = [&](const std::string &what) { kept.push_back({what, rowsNow(), session.readDomain("RAM")}); };
	auto gated = [&](const std::function<void()> &meanwhile) {
		std::promise<void> go;
		std::shared_future<void> gate = go.get_future().share();
		std::atomic<bool> holding{false};
		session.onMachine([gate, &holding](ce_session *) {
			holding = true;
			gate.wait();
		});
		/* the window answered while it waits: a script's turn on the machine's thread may be waiting for it */
		CHECK(d.until([&] { return holding.load(); }, 30));
		meanwhile();
		go.set_value();
	};
	/* the movie of five rows again, its states kept (or frame 0's alone, greenzone off), the machine on frame 0 */
	auto begin = [&](bool greenzone) {
		session.recordingMode.set(false);
		session.turboSeek.set(false);
		session.speedPercent.set(100);
		session.unthrottled.set(false);
		session.autoRestore.set(false);
		session.key("Down", false);
		pad(false);
		session.run("clearAutohold", {}, error);
		session.greenzonePeriod.set(greenzone ? 1 : 0);
		settle(0.05);
		session.run("seek", {int64_t{0}}, error);
		CHECK(d.until([&] { return session.frame.get() == 0 && session.seekingTo.get() == -1 && !session.running.get(); }, 30));
		inputs.resize(L);
		for (int64_t f = 0; f < L; f++) inputs.set(f, movie[static_cast<size_t>(f)]);
		session.edited(0);
		session.run("clearGreenzone", {}, error);
		for (int64_t f = 0; f < L; f++) session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == L; }, 20));
		session.run("seek", {int64_t{0}}, error);
		CHECK(d.until([&] { return session.frame.get() == 0 && session.seekingTo.get() == -1 && !session.running.get(); }, 30));
		CHECK(lua.run("TAP, HOLD, turns = -1, false, {}", "reset", error));
		settle();
		CHECK(rowsNow() == movie);
	};
	CHECK(lua.run(R"(TAP, HOLD, turns = -1, false, {}
event.onframestart(function() if HOLD or emu.framecount() == TAP then joypad.set({["P1 Down"] = true}) end end)
event.onframeend(function() turns[#turns + 1] = (emu.framecount() - 1) .. "=" .. (joypad.getwithmovie()["P1 Down"] and "D" or ".") end))", "turns", error));
	/* the frames each frame's end was told the core had been handed Down, from the end of the movie */
	auto handed = [&] {
		said.clear();
		CHECK(lua.run("print(table.concat(turns, ' '))", "said", error));
		std::map<int64_t, char> out;
		std::istringstream in(said.empty() ? std::string() : said.back());
		for (std::string w; in >> w;)
			if (const size_t eq = w.find('='); eq != std::string::npos) out[std::stoll(w.substr(0, eq))] = w[eq + 1];
		return out;
	};
	auto press = [&](const std::string &how, bool on) {
		if (how == "key") session.key("Down", on);
		else if (how == "pad") pad(on);
		else if (how == "autohold" && on) CHECK(session.run("toggleAutohold", {std::string("P1 Down")}, error).has_value());
		else if (how == "autofire" && on) CHECK(session.run("toggleAutofire", {std::string("P1 Down")}, error).has_value());
		else if (how == "column" && on) CHECK(roll.run("toggleAutoHold", {std::string("P1 Down")}, error) == Value(true));
		else if (how == "script" && on) CHECK(lua.run("HOLD = true", "hold", error));
		else if (how == "tap old" && on) CHECK(lua.run("TAP = 2", "tap", error));
		else if (how == "tap new" && on) CHECK(lua.run("TAP = " + std::to_string(L + 2), "tap", error));
		if (!on)
		{
			session.run("clearAutohold", {}, error);
			if (how == "column") CHECK(roll.run("toggleAutoHold", {std::string("P1 Down")}, error) == Value(false));
			lua.run("TAP, HOLD = -1, false", "release", error);
		}
		settle(0.1);
	};
	auto serial = [&] {
		Picture::Frame shown;
		session.screen.takeIfNewer(0, shown);
		return shown.serial;
	};

	/* each way of pressing, recording and not, with Turbo seek and without, from a greenzone that has
	 * every frame (the seek starts on the end) and from one with frame 0's alone (it plays the movie's
	 * own five frames first, holding the button all the while) */
	for (const bool turbo : {false, true})
		for (const bool greenzone : {true, false})
			for (const bool record : {true, false})
			{
				std::map<std::string, std::string> got;
				for (const std::string how : {"key", "pad", "autohold", "autofire", "column", "script", "tap old", "tap new", "autofire, played"})
				{
					if (how == "pad" && padButton.empty()) continue;
					const std::string name = std::string(turbo ? "turbo, " : "") + (greenzone ? "" : "greenzone off, ") +
						(record ? "recording, " : "read-only, ") + how;
					begin(greenzone);
					session.recordingMode.set(record);
					session.turboSeek.set(turbo);
					const bool played = how == "autofire, played";
					press(played ? std::string("autofire") : how, true);
					const uint64_t was = serial();
					ran = 0;
					if (played)
					{
						/* the way it is compared with: to the end, then playing */
						session.run("seek", {L}, error);
						CHECK(d.until([&] { return session.frame.get() == L && !session.running.get() && session.seekingTo.get() == -1; }, 30));
						settle();
						session.run("play", {}, error);
						CHECK(d.until([&] { return session.frame.get() >= To; }, 30));
						session.run("pause", {}, error);
						CHECK(d.until([&] { return !session.running.get(); }, 20));
						settle();
						while (inputs.size() > To) inputs.resize(To);
					}
					else
					{
						session.run("seek", {To}, error);
						CHECK(d.until([&] { return session.frame.get() == To && !session.running.get() && session.seekingTo.get() == -1; }, 30));
						settle();
					}
					const std::vector<Buttons> rows = rowsNow();
					const std::map<int64_t, char> told = handed();
					const uint64_t drawn = serial() - was;
					press(played ? std::string("autofire") : how, false);
					const std::string t = text(rows);
					got[how] = t.size() >= static_cast<size_t>(L) ? t.substr(L) : t;
					/* the movie's own rows as they were, whatever was held */
					bool same = rows.size() == static_cast<size_t>(To);
					for (size_t f = 0; same && f < static_cast<size_t>(L); f++) same = rows[f] == movie[f];
					/* and what the core was handed on each new frame, its row */
					bool handedRows = true;
					for (int64_t f = L; f < To && f < static_cast<int64_t>(rows.size()); f++)
						if (const auto it = told.find(f); it == told.end() || (it->second == 'D') != rows[static_cast<size_t>(f)].test(down)) handedRows = false;
					std::printf("  past the end, %s: %s, %lld frames run, %llu pictures\n", name.c_str(), t.c_str(), static_cast<long long>(ran.load()),
						static_cast<unsigned long long>(drawn));
					CHECK(same);
					CHECK(handedRows);
					if (turbo && !played) CHECK(drawn == 1);   /* only the last frame drawn, as Turbo seek draws */
					keep(name);
				}
				const std::string all(To - L, 'D'), none(To - L, '.');
				std::string tap = none;
				tap[2] = 'D';
				CHECK(got["key"] == (record ? all : none));
				if (!padButton.empty()) CHECK(got["pad"] == (record ? all : none));
				CHECK(got["script"] == (record ? all : none));
				CHECK(got["autohold"] == all);
				CHECK(got["column"] == all);
				CHECK(got["autofire"] == got["autofire, played"] && got["autofire"] == "D.D.D.D.");
				CHECK(got["tap old"] == none);
				CHECK(got["tap new"] == (record ? tap : none));
			}

	/* The movie edited while the seek plays (greenzone off, so it plays the movie's own frames, slowly):
	 * a frame it reaches is the movie's if the movie has it then, and is added if not. The edits
	 * are made between two frames, with the machine's thread held. */
	auto slowSeek = [&](bool record) {
		begin(false);
		session.recordingMode.set(record);
		press("key", true);
		session.speedPercent.set(10);
		CHECK(session.run("seek", {To}, error).has_value());
	};
	auto finish = [&] {
		CHECK(d.until([&] { return session.frame.get() == To && !session.running.get() && session.seekingTo.get() == -1; }, 60));
		settle();
		press("key", false);
		session.speedPercent.set(100);
		return text(rowsNow());
	};
	{
		/* made shorter before the machine reaches its end: the frames taken out are added again from what is held */
		slowSeek(true);
		CHECK(d.until([&] { return session.frame.get() >= 1; }, 30));
		int64_t at = -1;
		gated([&] {
			at = session.frame.get();
			inputs.resize(3);
			session.edited(3);
		});
		const std::string t = finish();
		std::printf("  past the end: the movie cut to 3 rows on frame %lld: %s\n", static_cast<long long>(at), t.c_str());
		CHECK(at < 3 && t == "AB" + std::string("A") + std::string(To - 3, 'D'));
		keep("cut while the seek played");
	}
	{
		/* made longer past where the machine is: the empty frames given are the movie's, and are not changed */
		slowSeek(true);
		CHECK(d.until([&] { return session.frame.get() >= L + 1; }, 30));
		int64_t had = -1;
		gated([&] {
			had = inputs.size();
			inputs.resize(had + 3);
			session.edited(had);
		});
		const std::string t = finish();
		std::printf("  past the end: three empty rows given after row %lld: %s\n", static_cast<long long>(had), t.c_str());
		CHECK(had > L && had + 3 < To);
		CHECK(t == "ABABB" + std::string(static_cast<size_t>(had - L), 'D') + "..." + std::string(static_cast<size_t>(To - had - 3), 'D'));
		keep("made longer while the seek played");
	}
	{
		/* paused on the way (Cancel Seek): the frames added so far stay, and no more come */
		slowSeek(true);
		CHECK(d.until([&] { return session.frame.get() >= L + 2; }, 30));
		int64_t at = -1;
		gated([&] {
			at = session.frame.get();
			session.run("pause", {}, error);
		});
		CHECK(d.until([&] { return !session.running.get(); }, 20));
		settle(0.4);
		press("key", false);
		session.speedPercent.set(100);
		const std::string t = text(rowsNow());
		std::printf("  past the end: paused on frame %lld: %s\n", static_cast<long long>(at), t.c_str());
		CHECK(session.frame.get() == at && inputs.size() == at && t == "ABABB" + std::string(static_cast<size_t>(at - L), 'D'));
		keep("paused on the way");
	}
	{
		/* Turbo seek far past the end: the window is answered between frames, and Cancel Seek stops it */
		begin(true);
		session.recordingMode.set(true);
		session.turboSeek.set(true);
		press("key", true);
		const uint64_t was = serial();
		CHECK(session.run("seek", {L + 100000}, error).has_value());
		CHECK(d.until([&] { return session.frame.get() > L + 200; }, 60));
		double longest = 0;
		for (int i = 0; i < 50; i++)
		{
			const auto t0 = std::chrono::steady_clock::now();
			session.onMachineWait([](ce_session *) {});
			longest = std::max(longest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		session.run("pause", {}, error);
		CHECK(d.until([&] { return !session.running.get() && session.seekingTo.get() == -1; }, 20));
		settle(0.3);
		const int64_t at = session.frame.get();
		press("key", false);
		const std::vector<Buttons> rows = rowsNow();
		bool all = rows.size() == static_cast<size_t>(at) && at < L + 100000;
		for (size_t f = L; all && f < rows.size(); f++) all = rows[f] == pressed;
		std::printf("  past the end: Turbo seek to %lld cancelled on %lld; the window waited at most %.1f ms for the machine; %llu pictures\n",
			static_cast<long long>(L + 100000), static_cast<long long>(at), longest, static_cast<unsigned long long>(serial() - was));
		CHECK(all);
		CHECK(longest < 1000);
		CHECK(serial() - was <= 1);
	}
	{
		/* the way back after an edit, recording with the key held: it adds nothing, and changes nothing */
		begin(true);
		session.recordingMode.set(true);
		CHECK(session.run("seek", {To}, error).has_value());
		CHECK(d.until([&] { return session.frame.get() == To && !session.running.get() && session.seekingTo.get() == -1; }, 30));
		settle();
		session.autoRestore.set(true);
		press("key", true);
		const std::vector<Buttons> was = rowsNow();
		inputs.set(1, only);
		session.edited(1);
		CHECK(d.until([&] { return session.frame.get() < To; }, 30));
		CHECK(d.until([&] { return session.frame.get() == To && !session.running.get() && session.seekingTo.get() == -1; }, 30));
		settle(0.3);
		press("key", false);
		std::vector<Buttons> want = was;
		want[1] = only;
		std::printf("  past the end: the way back after an edit: %s\n", text(rowsNow()).c_str());
		CHECK(rowsNow() == want);
		keep("the way back after an edit");
	}
	{
		/* A branch of eight frames, the movie cut to five: Jump To, and a load in the old control
		 * scheme, add the frames past the end from what is held; a load puts the branch's own back */
		for (const std::string how : {"jump", "old load", "load"})
		{
			begin(true);
			session.run("seek", {L}, error);
			CHECK(d.until([&] { return session.frame.get() == L && !session.running.get() && session.seekingTo.get() == -1; }, 20));
			/* the branch's three frames given first, then played to, so no edit sends the machine back */
			inputs.resize(L + 3);
			for (int64_t f = L; f < L + 3; f++) inputs.set(f, only);
			session.edited(L);
			settle();
			for (int64_t f = L; f < L + 3; f++) session.run("frameAdvance", {}, error);
			CHECK(d.until([&] { return session.frame.get() == L + 3 && inputs.size() == L + 3; }, 20));
			settle();
			const int64_t made = branches.made.get();
			CHECK(branches.run("create", {std::string(how)}, error).has_value());
			CHECK(d.until([&] { return branches.made.get() > made; }, 30));
			settle(0.3);
			session.run("seek", {L}, error);
			CHECK(d.until([&] { return session.frame.get() == L && !session.running.get(); }, 20));
			inputs.resize(L);
			session.edited(L);
			settle();
			const int64_t index = branches.count.get() - 1;
			branches.oldControlScheme.set(how == "old load");
			session.recordingMode.set(true);
			press("key", true);
			if (how == "jump") CHECK(branches.run("jumpTo", {index}, error).has_value());
			else CHECK(branches.run("load", {index}, error).has_value());
			CHECK(d.until([&] { return session.frame.get() == L + 3 && !session.running.get() && session.seekingTo.get() == -1; }, 30));
			settle(0.3);
			press("key", false);
			branches.oldControlScheme.set(false);
			const std::string t = text(rowsNow());
			std::printf("  past the end: a branch's %s: %s\n", how.c_str(), t.c_str());
			CHECK(t == (how == "load" ? "ABABBAAA" : "ABABBDDD"));
			keep("a branch's " + how);
		}
	}
	session.setScriptTurns({}, {});
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	/* what the core did: each run's RAM is the RAM of a machine started for its rows */
	for (const Played &p : kept)
	{
		const bool same = p.ram == ramOfRows(package, rom, p.rows);
		if (!same) std::printf("  past the end: not the fresh machine's RAM: %s\n", p.what.c_str());
		CHECK(same);
	}
	std::printf("past the end rows: %zu machines compared with fresh ones, in %.0f s\n", kept.size(),
		std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count());
	(void)downAt;
	std::error_code ec;
	fs::remove_all(dir, ec);
	return failures == before;
}

/* A drag over many frames, past which the machine is, goes back once
 * (issue 689). Each frame the drag crosses is an edit of its own, sent while
 * the machine was still going back for the one before; going back for each
 * in turn replayed from a stored state to every frame of the drag, and the
 * machine was seen stepping back a frame at a time for minutes. Now the
 * machine goes back once, to the earliest frame edited, from the nearest
 * state at or before it, with Turbo seek on and off alike. */
bool dragGoesBackOnce(const char *package, const char *rom)
{
	const int before = failures;
	for (const bool turbo : {true, false})
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		/* there at once; the setting tried is the way back's */
		session.turboSeek.set(true);
		PianoRollViewModel roll(d, inputs, session);
		std::string error;
		openGame(session, package, std::string(rom), error);
		CHECK(d.until([&] { return session.isOpen.get(); }, 60));
		session.greenzonePeriod.set(20);
		CHECK(roll.run("fill", {int64_t{400}}, error).has_value());
		CHECK(d.until([&] { return roll.frameCount.get() >= 400; }, 20));
		CHECK(session.run("seek", {int64_t{380}}, error).has_value());
		CHECK(d.until([&] { return session.frame.get() == 380 && session.seekingTo.get() == -1; }, 60));
		session.turboSeek.set(turbo);
		d.until([] { return false; }, 0.2);
		static std::atomic<int64_t> ran{0};
		session.onMachineWait([&](ce_session *s) {
			if (s != nullptr) ce_session_add_frame_watch(s, [](void *, ce_session *) { ran.fetch_add(1); }, nullptr);
		});
		ran.store(0);
		/* the drag: frame 300, then 299, and on up the roll to 201, sent while
		 * the machine is busy, as a machine slower than the synthetic core's
		 * is (PCSX2's) while the window sends them */
		session.onMachine([](ce_session *) { std::this_thread::sleep_for(std::chrono::milliseconds(300)); });
		for (int64_t f = 300; f >= 201; f--) roll.run("paint", {f, f, int64_t{4}, true}, error);
		CHECK(d.until([&] { return session.frame.get() == 201 && session.seekingTo.get() == -1 && !session.running.get(); }, 60));
		d.until([] { return false; }, 0.3);
		std::printf("drag goes back once (Turbo seek %s): 100 edits, the machine ran %lld frames and is on %lld\n",
			turbo ? "on" : "off", static_cast<long long>(ran.load()), static_cast<long long>(session.frame.get()));
		/* once, from the state at 200: not a replay for each of the 100 */
		CHECK(ran.load() < 30);
		CHECK(session.frame.get() == 201);
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	return failures == before;
}

/* A long movie plays as fast as a short one (issue 548): each frame the
 * machine plays, the piano roll finds the movie's last input again and the
 * Macro tool reads the movie's columns; both walked or wrote out the whole
 * movie, so a 400,000-frame movie played at a fraction of a 1,000-frame
 * one's speed. The columns read through the engine are the ones the movie's
 * text has */
bool longMovie(const char *package, const char *rom)
{
	const int before = failures;
	double seconds[2] = {0, 0};
	const int64_t lengths[2] = {1000, 400000};
	for (int i = 0; i < 2; i++)
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		PianoRollViewModel roll(d, inputs, session);
		MacroToolViewModel macros(d, roll, session);
		std::string error;
		openGame(session, package, std::string(rom), error);
		CHECK(d.until([&] { return session.isOpen.get(); }, 60));
		session.unthrottled.set(true);
		roll.run("insertFrames", {int64_t{0}, lengths[i]}, error);
		roll.run("toggle", {int64_t{10}, int64_t{0}}, error);
		d.until([] { return false; }, 0.2);
		CHECK(inputs.size() == lengths[i] && roll.lastInputFrame.get() == 10);
		{
			const std::string all = inputs.text();
			ce_movie_log *log = ce_movie_log_new();
			std::string key;
			if (ce_movie_log_parse(log, all.data(), all.size()) == 0)
				if (const char *k = ce_movie_log_key(log)) key = k;
			ce_movie_log_free(log);
			CHECK(!key.empty() && inputs.key() == key);
		}
		/* a frame at a time, each one's news taken in before the next, as a
		 * window showing every frame does */
		const int64_t from = session.frame.get();
		const auto start = std::chrono::steady_clock::now();
		for (int64_t f = from + 1; f <= from + 100; f++)
		{
			session.run("frameAdvance", {}, error);
			if (!d.until([&] { return session.frame.get() == f && roll.currentFrame.get() == f; }, 30)) break;
		}
		seconds[i] = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		CHECK(session.frame.get() == from + 100);
		CHECK(roll.lastInputFrame.get() == 10 && roll.runEndFrame.get() == lengths[i] - 1);
		std::printf("a %lld-frame movie: 100 frames played in %.2f s\n", static_cast<long long>(lengths[i]), seconds[i]);
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	CHECK(seconds[1] < seconds[0] * 4 + 0.5);
	return failures == before;
}

/* A seek stopped on the way (issue 559): with the greenzone off, a step of
 * rewind replays the movie from frame 0, which in a long movie takes
 * minutes. Letting go of rewind stops the replay where it has got to, the
 * machine on that frame with its picture, and closing does not wait for the
 * replay to end. */
bool seekStopped(const char *package, const char *rom)
{
	const int before = failures;
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	session.unthrottled.set(true);
	session.greenzonePeriod.set(0);
	const int64_t far = 200000;
	roll.run("insertFrames", {int64_t{0}, far + 10}, error);
	session.run("seek", {far}, error);
	CHECK(d.until([&] { return session.frame.get() == far; }, 120));
	/* a step of rewind from there replays from frame 0; let go at once */
	const int64_t opens = session.opens.get();
	const auto start = std::chrono::steady_clock::now();
	session.holdRewind(true);
	d.until([] { return false; }, 0.3);
	session.holdRewind(false);
	/* the frame is told once the step is over, stopped or not */
	d.until([&] { return session.frame.get() != far; }, 120);
	const int64_t landed = session.frame.get();
	const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	std::printf("a step of rewind from frame %lld, let go after 0.3 s, stopped on frame %lld after %.2f s\n",
		static_cast<long long>(far), static_cast<long long>(landed), seconds);
	CHECK(landed > 0 && landed < far / 2);
	CHECK(session.isOpen.get() && session.opens.get() == opens);
	/* the machine goes on from there: a frame advance is the next frame */
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == landed + 1; }, 30));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return failures == before;
}

/* A package that names the controls TAStudio shows at first (issue 544):
 * a project with no piano roll of its own hides every other control, and a
 * package that names none keeps Chimera's rule, which hides none of the
 * synthetic pad's */
bool shownColumns(const char *package, const char *plainPackage, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(package, ec) == 0 || ec)
	{
		std::printf("SKIP the shown columns: no package naming them\n");
		return true;
	}
	const int before = failures;
	for (const char *p : {package, plainPackage})
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		PianoRollViewModel roll(d, inputs, session);
		std::string error;
		openGame(session, p, std::string(rom), error);
		CHECK(d.until([&] { return session.isOpen.get() && roll.frames().columnCount() > 0; }, 60));
		d.until([] { return false; }, 0.5);
		const std::string hidden = roll.hiddenColumns.get();
		if (p == package)
			CHECK(hidden == "P1 B\nP1 Down\nP1 Left\nP1 Right\nP1 Select\nP1 Up");   /* every control but P1 A and P1 Start */
		else
			CHECK(hidden.empty());
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	return failures == before;
}

/* The roll makes no column for a control the core says the machine lacks (issue 635): not a hidden one. The
 * package has thirteen buttons and two analog controls, of which the core says the first ten buttons and the
 * first analog control are plugged in: Power, Key A, Key B and P2 Dial are not. What the movie holds for them
 * stays in the movie, and no edit of the window writes there. */
bool unpluggedControls(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(package, ec) == 0 || ec)
	{
		std::printf("SKIP the controls not plugged in: no package that says which controls the machine has\n");
		return true;
	}
	/* the rule alone: no answer from the core (an empty list) leaves every control a column */
	{
		using Axis = SessionViewModel::Axis;
		Axis plugged, lacking;
		plugged.name = "P1 Dial";
		lacking.name = "P2 Dial";
		lacking.active = false;
		const std::vector<std::string> names{"A", "B", "C"};
		CHECK((SessionViewModel::inactiveControlsOf(names, {}, {plugged}) == std::set<std::string>{}));
		CHECK((SessionViewModel::inactiveControlsOf(names, {true, false, true}, {plugged, lacking}) == std::set<std::string>{"B", "P2 Dial"}));
	}
	const int before = failures;
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	ControlsViewModel controls(d, session, &roll);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get() && roll.frames().columnCount() > 0; }, 60));
	CHECK(session.buttonNames().size() == 13 && session.axes().size() == 2);
	const std::set<std::string> lacking{"Power", "Key A", "Key B", "P2 Dial"};
	CHECK(session.inactiveControls() == lacking);
	/* the controller window's tabs are of the controls there are: P2 Dial lacking, the analog
	 * controls have no Player 2 tab; Player 2 keeps its buttons' tab (issue 677) */
	std::printf("controls not plugged in: button tabs %s, analog tabs %s\n", controls.buttonGroups.get().c_str(), controls.axisGroups.get().c_str());
	CHECK(controls.axisGroups.get() == "[\"Player 1\"]");
	CHECK(controls.buttonGroups.get().find("\"Player 2\"") != std::string::npos);
	/* player 2 has a key (a player with nothing bound has no columns, issue 622) */
	{
		std::vector<std::string> texts = session.bindingTexts();
		texts.resize(session.buttonNames().size());
		texts[8] = "F2";
		session.setBindingTexts(texts);
	}
	auto names = [&] {
		std::vector<std::string> out;
		for (int32_t c = 0; c < roll.frames().columnCount(); c++) out.push_back(roll.frames().columnName(c));
		return out;
	};
	auto has = [&](const std::string &n) {
		const std::vector<std::string> all = names();
		return std::find(all.begin(), all.end(), n) != all.end();
	};
	/* ten buttons and the one analog control: no column for the others, in the order of the rest */
	CHECK(roll.frames().columnCount() == 11 && has("P1 Up") && has("P2 B") && has("P1 Dial"));
	CHECK(!has("Power") && !has("Key A") && !has("Key B") && !has("P2 Dial"));
	CHECK(names().front() == "P1 Up" && names().back() == "P1 Dial" && roll.frames().columnIsNumber(10) && !roll.frames().columnIsNumber(9));
	for (int32_t c = 0; c < roll.frames().columnCount(); c++) CHECK(!roll.frames().columnHidden(c));
	/* the lists of columns are of the ones there are: the menu's, the patterns, the groups, the macros' */
	auto rowsOf = [&](const char *name) -> RowModel * {
		for (const auto &r : roll.rowLists())
			if (r.name == name) return r.model;
		return nullptr;
	};
	auto textOf = [&](RowModel *m, int64_t row, int32_t column) {
		std::string t;
		fromValue(m->cell(row, column), t);
		return t;
	};
	for (const char *list : {"columns", "patterns"})
	{
		RowModel *m = rowsOf(list);
		CHECK(m != nullptr && m->rowCount() == 11);
		if (m == nullptr) continue;
		for (int64_t i = 0; i < m->rowCount(); i++) CHECK(lacking.count(textOf(m, i, 0)) == 0);
		CHECK(textOf(m, 10, 0) == "P1 Dial");
	}
	/* a pattern's row is its own control's: the Dial's range, not a button's */
	{
		RowModel *m = rowsOf("patterns");
		CHECK(m != nullptr && textOf(m, 9, 0) == "P2 B" && std::get<bool>(m->cell(9, 4)) && !std::get<bool>(m->cell(10, 4)) && textOf(m, 10, 0) == "P1 Dial");
	}
	{
		RowModel *m = rowsOf("columnGroups");
		bool any = false;
		for (int64_t i = 0; m != nullptr && i < m->rowCount(); i++) any = any || textOf(m, i, 0).rfind("Keys (", 0) == 0;
		CHECK(!any);
	}
	/* no column to hide, show, hold or give a pattern; the hidden set has nothing of them */
	/* (the package's own defaults hide keyboard keys: that stays as it was) */
	const std::string hiddenWas = roll.hiddenColumns.get();
	CHECK(!roll.run("hideColumn", {std::string("Key A")}, error).has_value());
	CHECK(!roll.run("toggleAutoHold", {std::string("Power")}, error).has_value());
	CHECK(!roll.run("setPattern", {std::string("P2 Dial"), std::string("5 x1"), int64_t{0}}, error).has_value());
	CHECK(roll.hiddenColumns.get() == hiddenWas);
	/* a press goes by the column of the roll: the last column is the Dial, the one before it P2 B */
	CHECK(roll.run("insertFrames", {int64_t{0}, int64_t{6}}, error).has_value());
	CHECK(roll.run("press", {int64_t{1}, int64_t{10}, false}, error).has_value() && roll.pickedAxis.get() == 0 && roll.pickedColumn.get() == 10);
	roll.run("unpick", {}, error);
	CHECK(roll.pickedColumn.get() == -1);
	CHECK(roll.run("press", {int64_t{2}, int64_t{9}, false}, error).has_value() && inputs.at(2).test(9) && !inputs.at(2).test(8));
	CHECK(roll.run("drag", {int64_t{3}, int64_t{9}}, error).has_value() && inputs.at(3).test(9));
	CHECK(!roll.run("press", {int64_t{2}, int64_t{11}, false}, error).has_value());
	/* what the movie holds for a control that is not plugged in stays, whatever the window edits */
	roll.run("toggle", {int64_t{4}, int64_t{10}}, error);   /* Power, by its place among the buttons */
	roll.run("toggle", {int64_t{4}, int64_t{12}}, error);   /* Key B */
	CHECK(inputs.at(4).test(10) && inputs.at(4).test(12));
	roll.editHiddenColumns.set(true);
	CHECK(roll.run("clearFrames", {int64_t{4}, int64_t{4}}, error).has_value());
	CHECK(inputs.at(4).test(10) && inputs.at(4).test(12));
	CHECK(roll.run("press", {int64_t{4}, int64_t{0}, false}, error).has_value());
	CHECK(inputs.at(4).test(0) && inputs.at(4).test(10));
	roll.run("clearFrames", {int64_t{2}, int64_t{3}}, error);
	CHECK(!inputs.at(2).test(9) && !inputs.at(3).test(9) && inputs.at(4).test(10));
	/* a frame recorded does not overwrite them either */
	{
		session.recordingMode.set(true);
		session.run("seek", {int64_t{4}}, error);
		CHECK(d.until([&] { return session.frame.get() == 4; }, 20));
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == 5; }, 20));
		CHECK(inputs.at(4).test(10) && inputs.at(4).test(12));
		session.recordingMode.set(false);
	}
	/* the macros' columns are the movie's that have one */
	{
		MacroToolViewModel macros(d, roll, session);
		d.until([] { return false; }, 0.2);
		const std::vector<std::string> keys = roll.macroKeys();
		CHECK(keys.size() == 11 && std::find(keys.begin(), keys.end(), "Power") == keys.end() && std::find(keys.begin(), keys.end(), "P2 B") != keys.end());
		const std::string macro = roll.macroText(0, 5, {}, false, true, error);
		CHECK(!macro.empty() && macro.find("Power") == std::string::npos && macro.find("Key B") == std::string::npos && macro.find("P1 Dial") != std::string::npos);
	}
	/* what a project keeps by name is kept: a hidden column named for a control with no column stays in the set,
	 * and no column takes its place; hiding a column that is there hides just it */
	roll.setHiddenColumns({"Power", "P1 Up"});
	CHECK(roll.hiddenColumns.get() == "P1 Up\nPower");
	CHECK(roll.frames().columnCount() == 11 && roll.frames().columnHidden(0) && !roll.frames().columnHidden(1));
	for (int32_t c = 1; c < roll.frames().columnCount(); c++) CHECK(!roll.frames().columnHidden(c));
	CHECK(roll.run("newRoll", {}, error).has_value() && roll.rollCount.get() == 2);
	/* the new roll shows what was hidden in the first (P1 Up) and hides the rest of the columns there are: by name, so
	 * the Dial, the last column, is not taken for another control */
	CHECK(roll.frames().columnCount() == 11 && !roll.frames().columnHiddenIn(0, 0) && roll.frames().columnHiddenIn(0, 1) &&
		roll.frames().columnHiddenIn(0, 10) && roll.frames().columnHiddenIn(1, 0) && !roll.frames().columnHiddenIn(1, 1));
	roll.run("deleteRoll", {}, error);
	roll.run("showAllColumns", {}, error);
	/* Config > Controllers: no box for a column that is not there, and none shown or hidden by a tab's */
	{
		RowModel *buttons = nullptr, *analog = nullptr;
		for (const auto &r : controls.rowLists())
		{
			if (r.name == "buttons") buttons = r.model;
			if (r.name == "analog") analog = r.model;
		}
		CHECK(buttons != nullptr && analog != nullptr && buttons->columnName(7) == "hasColumn" && analog->columnName(10) == "hasColumn");
		if (buttons != nullptr && analog != nullptr)
		{
			auto flagOf = [&](RowModel *m, int64_t row, int32_t column) {
				bool b = false;
				fromValue(m->cell(row, column), b);
				return b;
			};
			for (int64_t i = 0; i < buttons->rowCount(); i++) CHECK(flagOf(buttons, i, 7) == (lacking.count(textOf(buttons, i, 0)) == 0));
			for (int64_t i = 0; i < analog->rowCount(); i++) CHECK(flagOf(analog, i, 10) == (lacking.count(textOf(analog, i, 0)) == 0));
		}
		CHECK(controls.run("edit", {}, error).has_value());
		controls.run("showColumn", {std::string("Power"), false}, error);
		controls.run("showColumns", {std::string("buttons"), std::string(""), false}, error);
		controls.run("save", {}, error);
		const std::string hidden = roll.hiddenColumns.get();
		CHECK(hidden.find("Power") == std::string::npos && hidden.find("Key A") == std::string::npos && hidden.find("P1 Up") != std::string::npos);
		roll.run("showAllColumns", {}, error);
	}
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return failures == before;
}

/* A game core's project that holds no file and has no title, as OpenSamurai's and open4Dboxing's (issue 705):
 * it is known by its core's name, which Save Project As suggests and TAStudio's title shows, then by its file's
 * once saved; the next such project is known by its own name again, not by the file the last one was saved to */
bool namelessProject(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(package, ec) == 0 || ec)
	{
		std::printf("SKIP a project with no file: no package of a core whose projects hold none\n");
		return true;
	}
	const int before = failures;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-nameless-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir / "Cores");
	fs::create_directories(dir / "Firmware");
	fs::create_directories(dir / "Movies");
	fs::copy_file(package, dir / "Cores" / "synth-nofile.chimeraCore");
	const fs::path game = dir / "gridWalker.testrom";
	fs::copy_file(rom, game);
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (dir / "Cores").string(), error);
	installed.set("firmwareFolder", (dir / "Firmware").string(), error);
	session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
		[&installed] { return installed.firmwareFolders(); });
	NewProjectViewModel wizard(d, session, installed);
	const std::string movies = (dir / "Movies").string();
	auto suggested = [&] {
		std::string at;
		fromValue(session.run("suggestedProjectFile", {movies}, error).value_or(Value()), at);
		return at;
	};
	/* made with no file and no title, the game given as the core's firmware */
	auto make = [&](const std::string &title) {
		CHECK(wizard.run("chooseCore", {std::string("Synth NoFile")}, error).has_value());
		CHECK(wizard.run("chooseFirmware", {std::string("rom"), game.string()}, error).has_value());
		CHECK(wizard.set("title", title, error));
		CHECK(wizard.ready.get());
		CHECK(wizard.run("create", {}, error).has_value());
		CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 60));
	};
	CHECK(session.projectName.get().empty());
	make("");
	std::printf("a project with no file: title '%s', game '%s', name '%s', suggested %s\n", session.projectTitle.get().c_str(),
		session.gameName.get().c_str(), session.projectName.get().c_str(), suggested().c_str());
	CHECK(session.projectPath.get().empty() && session.projectTitle.get().empty() && session.gameName.get().empty());
	CHECK(session.projectName.get() == "Synth NoFile");
	CHECK(suggested() == (dir / "Movies" / "Synth NoFile.chimeraProject").string());
	/* saved under a name of the person's: known by it */
	const fs::path boxing = dir / "Movies" / "4dboxing.chimeraProject";
	CHECK(session.run("saveProject", {boxing.string()}, error).has_value());
	CHECK(d.until([&] { return session.projectPath.get() == boxing.string(); }, 20));
	CHECK(session.projectName.get() == "4dboxing" && suggested() == boxing.string());
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get() && !session.hasProject.get(); }, 20));
	CHECK(session.projectName.get().empty());
	/* the next project with no file: its own name, not the last one's file */
	make("");
	CHECK(session.projectPath.get().empty() && session.projectName.get() == "Synth NoFile");
	CHECK(suggested() == (dir / "Movies" / "Synth NoFile.chimeraProject").string());
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* a title given is the name */
	make("Samurai: any%");
	CHECK(session.projectName.get() == "Samurai: any%");
	CHECK(suggested() == (dir / "Movies" / "Samurai - any%.chimeraProject").string());
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* the saved one opened again: its file's name */
	session.run("openProject", {boxing.string()}, error);
	CHECK(d.until([&] { return session.isOpen.get() && session.projectPath.get() == boxing.string(); }, 60));
	CHECK(session.projectName.get() == "4dboxing");
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	removeTree(dir);
	return failures == before;
}

/* A bug report's zip holds the project's save data (issue 719): the files of the slots whose id starts with "save"
 * are listed and go in the zip beside the project, which then opens from the zip with the game alone given; the game
 * and memory of another slot never go */
bool reportSaveData(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(package, ec) == 0 || ec)
	{
		std::printf("SKIP a report's save data: no package with save data slots\n");
		return true;
	}
	const int before = failures;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-report-saves-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	for (const char *sub : {"Cores", "Firmware", "run", "unzipped"}) fs::create_directories(dir / sub);
	fs::copy_file(package, dir / "Cores" / "synth-saves.chimeraCore");
	/* the project beside its files, where it finds them when it opens */
	const fs::path game = dir / "run" / "walker.testrom", save = dir / "run" / "slot1.sav", saved = dir / "run" / "walker.dat",
		board = dir / "run" / "walker.nvmem";
	fs::copy_file(rom, game);
	/* a save under a name the synthetic core takes back (it takes only its own, as Opera's does: issue 716) */
	std::ofstream(save, std::ios::binary) << std::string(16, '\x05');
	std::ofstream(saved, std::ios::binary) << "a saved game";
	std::ofstream(board, std::ios::binary) << "the board's memory";
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (dir / "Cores").string(), error);
	installed.set("firmwareFolder", (dir / "Firmware").string(), error);
	session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
		[&installed] { return installed.firmwareFolders(); });
	NewProjectViewModel wizard(d, session, installed);
	SettingsViewModel settings(d, session);
	HelpViewModel help(d, session, settings);
	const fs::path project = dir / "run" / "walker.chimeraProject";
	CHECK(wizard.run("chooseCore", {std::string("Synth Saves")}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), game.string()}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("savedata"), save.string()}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("savedgame"), saved.string()}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("boardmemory"), board.string()}, error).has_value());
	CHECK(wizard.ready.get());
	CHECK(wizard.run("create", {project.string()}, error).has_value());
	CHECK(d.until([&] { return session.isOpen.get() && session.projectPath.get() == project.string(); }, 60));
	if (!session.isOpen.get()) std::printf("not open: %s / %s\n", wizard.status.get().c_str(), session.status.get().c_str());
	std::string text;
	CHECK(fromValue(help.run("makeReport", {}, error).value_or(Value()), text));
	const std::string files = help.reportFiles.get();
	std::printf("a report's files:\n%s\n", files.c_str());
	auto listed = [&](const fs::path &p) { return ("\n" + files + "\n").find("\n" + p.string() + "\n") != std::string::npos; };
	CHECK(listed(project) && listed(save) && listed(saved));
	CHECK(!listed(game) && !listed(board));
	CHECK(text.find("savedata: slot1.sav") != std::string::npos);
	const fs::path zip = dir / "report.zip";
	CHECK(help.run("saveReport", {zip.string(), std::string()}, error).has_value());
	std::vector<std::string> names;
	{
		mz_zip_archive z{};
		CHECK(mz_zip_reader_init_file(&z, zip.string().c_str(), 0));
		for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z); i++)
		{
			char name[512];
			mz_zip_reader_get_filename(&z, i, name, sizeof name);
			names.push_back(name);
			CHECK(mz_zip_reader_extract_to_file(&z, i, (dir / "unzipped" / name).string().c_str(), 0));
		}
		mz_zip_reader_end(&z);
	}
	/* the report, the project and its two saves (beside the logs a report also takes); never the game or the board's memory */
	auto has = [&](const char *name) { return std::find(names.begin(), names.end(), name) != names.end(); };
	CHECK(has("report.md") && has("walker.chimeraProject") && has("slot1.sav") && has("walker.dat"));
	CHECK(!has("walker.testrom") && !has("walker.nvmem"));
	CHECK(help.status.get().find("GitHub takes up to") == std::string::npos);
	/* unticked, a save stays out */
	{
		const fs::path some = dir / "some.zip";
		CHECK(help.run("saveReport", {some.string(), std::string(), project.string() + "\n" + saved.string()}, error).has_value());
		mz_zip_archive z{};
		CHECK(mz_zip_reader_init_file(&z, some.string().c_str(), 0));
		CHECK(mz_zip_reader_get_num_files(&z) == 3 && mz_zip_reader_locate_file(&z, "slot1.sav", nullptr, 0) < 0);
		mz_zip_reader_end(&z);
	}
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* the project in the zip opens with the game alone given beside it: its save data is there; the board's memory,
	 * which was never sent, is the one file asked for */
	fs::copy_file(game, dir / "unzipped" / "walker.testrom");
	session.run("openProject", {(dir / "unzipped" / "walker.chimeraProject").string()}, error);
	CHECK(d.until([&] { return session.resolvingFiles.get() || session.isOpen.get(); }, 60));
	std::string missing;
	for (const SessionViewModel::ProjectFile &f : session.projectFiles())
		if (!f.firmware && f.status != 0) missing += (missing.empty() ? "" : ", ") + f.name;
	std::printf("the project from the zip: files not found: %s\n", missing.empty() ? "none" : missing.c_str());
	CHECK(session.resolvingFiles.get() && missing == "walker.nvmem");
	if (session.resolvingFiles.get()) session.run("cancelOpen", {}, error);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get() && !session.resolvingFiles.get(); }, 20));
	removeTree(dir);
	return failures == before;
}

/* Save data given back as a zip (owner, 2026-12-02, issue 716): a zip in a save slot that does not take zips is opened
 * when the machine starts, and the core is given the files in it under their own names, so a core that takes only its
 * own names (the synthetic core, as Opera) takes it; a project of a plain file opens as before; a zip in a slot that
 * takes zips is given as it is; and a file a core's window saves is suggested under the game's name and the time */
bool saveZip(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(package, ec) == 0 || ec)
	{
		std::printf("SKIP save data as a zip: no package with save data slots\n");
		return true;
	}
	const int before = failures;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-save-zip-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	for (const char *sub : {"Cores", "Firmware"}) fs::create_directories(dir / sub);
	/* every project beside its files, where it finds them when it opens */
	fs::copy_file(package, dir / "Cores" / "synth-saves.chimeraCore");
	const fs::path game = dir / "walker.testrom";
	fs::copy_file(rom, game);
	/* a zip as the export writes one: stored, each file by its own name */
	auto zipOf = [](const fs::path &path, const std::vector<std::pair<std::string, std::string>> &files) {
		mz_zip_archive z{};
		bool ok = mz_zip_writer_init_file(&z, path.string().c_str(), 0);
		for (const auto &[name, bytes] : files) ok = ok && mz_zip_writer_add_mem(&z, name.c_str(), bytes.data(), bytes.size(), MZ_NO_COMPRESSION);
		ok = ok && mz_zip_writer_finalize_archive(&z);
		mz_zip_writer_end(&z);
		return ok;
	};
	const std::string note = "a note of my own\n";
	const fs::path exported = dir / "walker 2026-12-02 14.05.33.zip", renamed = dir / "renamed.zip", evil = dir / "evil.zip";
	CHECK(zipOf(exported, {{"card/slot1.sav", std::string(16, '\x07')}, {"notes.txt", note}}));
	CHECK(zipOf(renamed, {{"battery.sav", std::string(16, '\x07')}}));
	CHECK(zipOf(evil, {{"../notes.txt", note}}));
	/* a folder's own entry beside its file, two files of one name, more files than the slot takes, a zip
	 * damaged, and one far larger than save data (300 MB of zeros, which pack small) */
	const fs::path folders = dir / "folders.zip", twice = dir / "twice.zip", many = dir / "many.zip", damaged = dir / "damaged.zip",
		big = dir / "big.zip";
	CHECK(zipOf(folders, {{"card/", ""}, {"card/slot1.sav", std::string(16, '\x07')}, {"notes.txt", note}}));
	CHECK(zipOf(twice, {{"notes.txt", note}, {"notes.txt", "another"}}));
	CHECK(zipOf(many, {{"card/slot1.sav", std::string(16, '\x07')}, {"notes.txt", note}, {"slot1.sav", std::string(16, '\x05')}}));
	{
		std::ofstream out(damaged, std::ios::binary);
		std::ifstream in(exported, std::ios::binary);
		std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		bytes.resize(bytes.size() / 2);
		out << bytes;
	}
	{
		mz_zip_archive z{};
		const std::string zeros(size_t{300} << 20, '\0');
		CHECK(mz_zip_writer_init_file(&z, big.string().c_str(), 0) && mz_zip_writer_add_mem(&z, "notes.txt", zeros.data(), zeros.size(), MZ_BEST_SPEED) &&
			mz_zip_writer_finalize_archive(&z));
		mz_zip_writer_end(&z);
	}
	std::ofstream(dir / "slot1.sav", std::ios::binary) << std::string(16, '\x05');
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (dir / "Cores").string(), error);
	installed.set("firmwareFolder", (dir / "Firmware").string(), error);
	session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
		[&installed] { return installed.firmwareFolders(); });
	NewProjectViewModel wizard(d, session, installed);
	/* a project of the game and one more file in a slot; opened or refused, with why */
	auto open = [&](const char *slot, const fs::path &file, const char *project) {
		CHECK(wizard.run("chooseCore", {std::string("Synth Saves")}, error).has_value());
		CHECK(wizard.run("addFile", {std::string("rom"), game.string()}, error).has_value());
		if (!wizard.run("addFile", {std::string(slot), file.string()}, error)) return "not taken: " + error;
		const int64_t failed = session.openFailures.get();
		CHECK(wizard.run("create", {(dir / project).string()}, error).has_value());
		CHECK(d.until([&] { return session.isOpen.get() || session.openFailures.get() != failed; }, 60));
		std::string said = session.isOpen.get() ? "open" : "refused: " + session.status.get();
		if (session.isOpen.get())
		{
			session.run("close", {}, error);
			CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		}
		return said;
	};
	/* the files the machine holds, as Export Save Data reads them */
	auto saves = [&] {
		std::map<std::string, std::string> out;
		session.onMachineWait([&](ce_session *s) {
			for (int32_t i = 0, n = s != nullptr ? ce_session_savedata_count(s) : 0; i < n; i++)
			{
				std::string bytes(static_cast<size_t>(ce_session_savedata_size(s, i)), '\0');
				ce_session_savedata_read(s, i, 0, reinterpret_cast<uint8_t *>(bytes.data()), static_cast<int64_t>(bytes.size()));
				out[ce_session_savedata_name(s, i)] = bytes;
			}
		});
		return out;
	};
	/* the export taken back: the core is given its two files under their names, and its note is the one given */
	CHECK(wizard.run("chooseCore", {std::string("Synth Saves")}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("rom"), game.string()}, error).has_value());
	CHECK(wizard.run("addFile", {std::string("savedata"), exported.string()}, error).has_value());
	CHECK(wizard.run("create", {(dir / "back.chimeraProject").string()}, error).has_value());
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	{
		const auto held = saves();
		std::printf("save data held after the zip was given: %zu files, notes.txt '%s'\n", held.size(),
			held.count("notes.txt") ? held.at("notes.txt").c_str() : "(none)");
		CHECK(held.count("notes.txt") == 1 && held.at("notes.txt") == note);
	}
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* the project records the zip itself: opened again, as on another computer, it gives the same */
	session.run("openProject", {(dir / "back.chimeraProject").string()}, error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	CHECK(saves()["notes.txt"] == note);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	/* Export Save Data, the miniBox kit's window: a zip always, one file too, suggested as "{game} {date}.zip"
	 * for the window to fill in; the zip taken back */
	{
		CHECK(wizard.run("chooseCore", {std::string("Synth Saves")}, error).has_value());
		CHECK(wizard.run("addFile", {std::string("rom"), game.string()}, error).has_value());
		CHECK(wizard.run("set", {std::string("saveFiles"), int64_t{1}}, error).has_value());
		CHECK(wizard.run("create", {(dir / "one.chimeraProject").string()}, error).has_value());
		CHECK(d.until([&] { return session.isOpen.get(); }, 60));
		auto window = session.openCoreWindow("kit.savedata", error);
		CHECK(window != nullptr);
		const fs::path one = dir / "one.zip";
		if (window != nullptr)
		{
			auto prop = [&](const char *name) { return window->get(name).value_or(Value{}); };
			CHECK(d.until([&] { const Value v = prop("count"); return std::get_if<int64_t>(&v) != nullptr && std::get<int64_t>(v) == 1; }, 10));
			const Value suggested = prop("suggested");
			CHECK(std::get_if<std::string>(&suggested) != nullptr && std::get<std::string>(suggested) == "{game} {date}.zip");
			window->giveFile("export", CoreWindowViewModel::Write, one.string());
			CHECK(d.until([&] { const Value v = prop("last"); return std::get_if<std::string>(&v) != nullptr && std::get<std::string>(v) == "one.zip"; }, 10));
		}
		session.closeCoreWindow("kit.savedata");
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		std::vector<std::string> names;
		mz_zip_archive z{};
		if (mz_zip_reader_init_file(&z, one.string().c_str(), 0))
		{
			for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z); i++)
			{
				char name[256];
				mz_zip_reader_get_filename(&z, i, name, sizeof name);
				names.push_back(name);
			}
			mz_zip_reader_end(&z);
		}
		std::printf("one save file exported as a zip of: %zu file(s)\n", names.size());
		CHECK((names == std::vector<std::string>{"card/slot1.sav"}));
		CHECK(open("savedata", one, "one-back.chimeraProject") == "open");
	}
	/* a name the core does not take: refused by the core, as Opera refuses one */
	const std::string renamedSaid = open("savedata", renamed, "renamed.chimeraProject");
	std::printf("a zip of a file under another name: %s\n", renamedSaid.c_str());
	CHECK(renamedSaid.find("refused") == 0 && renamedSaid.find("battery.sav") != std::string::npos);
	/* a name that would leave the zip's place: refused by Chimera */
	const std::string evilSaid = open("savedata", evil, "evil.chimeraProject");
	std::printf("a zip of a name above itself: %s\n", evilSaid.c_str());
	CHECK(evilSaid.find("refused") == 0 && evilSaid.find("../notes.txt") != std::string::npos);
	/* a folder's entry is no file; the rest refused, each with why */
	CHECK(open("savedata", folders, "folders.chimeraProject") == "open");
	for (const auto &[zip, why] : std::vector<std::pair<fs::path, std::string>>{{twice, "two files in it are named \"notes.txt\""},
			 {many, "the slot would hold 3 files, and it takes at most 2"}, {damaged, "it is not a zip"},
			 {big, "its files come to more than 256 MB"}})
	{
		const std::string said = open("savedata", zip, (zip.stem().string() + ".chimeraProject").c_str());
		std::printf("%s: %s\n", zip.filename().string().c_str(), said.c_str());
		CHECK(said.find("refused") == 0 && said.find(why) != std::string::npos);
	}
	/* the same zip in a slot that takes zips is given as it is, never opened */
	CHECK(open("savedgame", evil, "kept.chimeraProject") == "open");
	/* a project of a plain file, as before */
	CHECK(open("savedata", dir / "slot1.sav", "plain.chimeraProject") == "open");
	/* the name a core's window suggests for a file, its placeholders filled in (owner, 2026-12-02): the game's file
	 * name and the time; any other name as it is; a game's name made fit for a file name; a project with no file of
	 * its own by its own name */
	{
		CHECK(wizard.run("chooseCore", {std::string("Synth Saves")}, error).has_value());
		CHECK(wizard.run("addFile", {std::string("rom"), game.string()}, error).has_value());
		CHECK(wizard.run("create", {}, error).has_value());
		CHECK(d.until([&] { return session.isOpen.get(); }, 60));
		auto filled = [&](const std::string &name) {
			std::string out;
			CHECK(fromValue(session.run("coreFileName", {name}, error).value_or(Value()), out));
			return out;
		};
		const std::string zipName = filled("{game} {date}.zip");
		std::printf("Export Save Data's file suggested as: %s\n", zipName.c_str());
		const std::regex when(R"(20[0-9]{2}-[01][0-9]-[0-3][0-9] [0-2][0-9]\.[0-5][0-9]\.[0-5][0-9])");
		CHECK(std::regex_match(zipName, std::regex("walker " + std::string(R"(20[0-9]{2}-[01][0-9]-[0-3][0-9] [0-2][0-9]\.[0-5][0-9]\.[0-5][0-9]\.zip)"))));
		CHECK(zipName.find_first_of(":<>|?*\"\\/") == std::string::npos);
		/* a name with no placeholder is the core's as it is; one Chimera does not know is left */
		CHECK(filled("registers.txt") == "registers.txt" && filled("battery.sav") == "battery.sav");
		CHECK(filled("{core} {game}.log") == "{core} walker.log" && filled("{game") == "{game" && filled("").empty());
		CHECK(std::regex_match(filled("trace {date}"), std::regex("trace " + std::string(R"([0-9-]{10} [0-9]{2}\.[0-9]{2}\.[0-9]{2})"))));
		CHECK(filled("{game}{game}") == "walkerwalker");
		(void)when;
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	/* a game whose name no file name may hold as it is: made fit (Windows takes none of :?*"<>|) */
	{
		const fs::path odd = dir / "odd" / "Zelda: Link's \"Awakening\" <DX>? .testrom";
		fs::create_directories(odd.parent_path());
		std::error_code oddEc;
		fs::copy_file(game, odd, oddEc);
		if (!oddEc)
		{
			CHECK(wizard.run("chooseCore", {std::string("Synth Saves")}, error).has_value());
			CHECK(wizard.run("addFile", {std::string("rom"), odd.string()}, error).has_value());
			CHECK(wizard.run("create", {}, error).has_value());
			CHECK(d.until([&] { return session.isOpen.get(); }, 60));
			std::string out;
			CHECK(fromValue(session.run("coreFileName", {std::string("{game}.zip")}, error).value_or(Value()), out));
			std::printf("a game of an awkward name, its file suggested as: %s\n", out.c_str());
			CHECK(out == "Zelda - Link's Awakening DX .zip");
			session.run("close", {}, error);
			CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
		}
	}
	removeTree(dir);
	return failures == before;
}

bool wideButtons(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(package, ec) == 0 || ec)
	{
		std::printf("SKIP the wide controller: no package with more than 64 buttons\n");
		return true;
	}
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	/* edits before the current frame run the machine back to where it was */
	session.autoRestore.set(true);
	session.turboSeek.set(true);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-wide-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	session.cacheFolder.set((dir / "cache").string());
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	const std::vector<std::string> names = session.buttonNames();
	CHECK(names.size() == 88);
	const size_t wide = 80;
	auto pressedIn = [&](int64_t frame) {
		std::string out;
		fromValue(session.run("movieInput", {frame}, error).value_or(Value()), out);
		return out;
	};
	/* a key bound to it, held over a frame recorded */
	std::vector<std::string> texts = session.bindingTexts();
	texts.resize(names.size());
	texts[wide] = "F9";
	session.setBindingTexts(texts);
	session.recordingMode.set(true);
	session.key("F9", true);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 1; }, 10));
	session.key("F9", false);
	CHECK(inputs.size() == 1 && inputs.at(0).test(wide) && !inputs.at(0).test(wide - 1));
	CHECK(pressedIn(0) == names[wide] + "\n");
	/* the roll shows the cell and flips it, a step to undo */
	CHECK(roll.frames().cell(0, static_cast<int32_t>(wide)) == Value(true));
	roll.run("toggle", {int64_t{0}, static_cast<int64_t>(wide)}, error);
	CHECK(!inputs.at(0).test(wide) && pressedIn(0).empty());
	roll.run("undo", {}, error);
	CHECK(inputs.at(0).test(wide));
	/* a script's hold and autohold reach the buttons past it too (recording
	 * again: an edit turns it off) */
	session.recordingMode.set(true);
	session.run("scriptHold", {names[wide + 1]}, error);
	session.run("toggleAutohold", {names[wide + 2]}, error);
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 2; }, 10));
	CHECK(inputs.at(1).test(wide + 1) && inputs.at(1).test(wide + 2) && !inputs.at(1).test(wide));
	std::string played;
	fromValue(session.run("playedButtons", {}, error).value_or(Value()), played);
	CHECK(played == names[wide + 1] + "\n" + names[wide + 2] + "\n");
	/* a key whose column is hidden in TAStudio (issue 762: a computer's keyboard with most of its
	 * columns hidden typed nothing while recording). While hidden columns are edited (the default) it
	 * goes into the movie as any other. With "allow editing hidden columns" off (user-decided,
	 * 2026-12-09): a hidden column's key held is still recorded, a hidden column nobody presses keeps
	 * what the frame had, and a shown column becomes what is held, as before */
	session.run("toggleAutohold", {names[wide + 2]}, error);
	texts[wide - 1] = "F10";
	session.setBindingTexts(texts);
	auto advanceTo = [&](int64_t frame) {
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == frame; }, 10));
	};
	CHECK(roll.editHiddenColumns.get());
	/* the package shows none of its keys' columns, as a computer's may: one shown, beside the hidden one */
	CHECK(roll.hiddenColumnSet().count(names[wide]) != 0 && roll.hiddenColumnSet().count(names[wide - 1]) != 0);
	CHECK(roll.run("showColumn", {names[wide - 1]}, error).has_value());
	session.key("F9", true);
	session.key("F10", true);
	advanceTo(3);
	session.key("F9", false);
	session.key("F10", false);
	CHECK(inputs.size() == 3 && inputs.at(2).test(wide) && inputs.at(2).test(wide - 1));
	roll.editHiddenColumns.set(false);
	CHECK(session.recordingMode.get());
	/* the hidden column's key held: recorded */
	session.key("F9", true);
	advanceTo(4);
	session.key("F9", false);
	CHECK(inputs.size() == 4 && inputs.at(3).test(wide) && !inputs.at(3).test(wide - 1));
	/* frame 2 recorded again with nothing held: the hidden column keeps its press, the shown one is let go */
	session.run("seek", {int64_t{2}}, error);
	CHECK(d.until([&] { return session.frame.get() == 2; }, 20));
	CHECK(session.recordingMode.get());
	advanceTo(3);
	CHECK(inputs.size() == 4 && inputs.at(2).test(wide) && !inputs.at(2).test(wide - 1));
	/* frame 3 again with the shown column's key held: written, the hidden press kept */
	session.key("F10", true);
	advanceTo(4);
	session.key("F10", false);
	CHECK(inputs.size() == 4 && inputs.at(3).test(wide) && inputs.at(3).test(wide - 1));
	roll.editHiddenColumns.set(true);
	roll.run("showAllColumns", {}, error);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	fs::remove_all(dir, ec);
	return true;
}

/* While a game plays, the window's lists change in place and are not made
 * again (issue 404): the run's end marker moving on, the step the frames
 * played join growing, the whole movie's macro zone growing with it, and
 * the Hex Editor's bytes read again. Each was told as a reset on every
 * frame, and a view builds every row it shows anew on a reset: the window
 * drew 13 to 20 frames a second while the machine ran 60. The Hex Editor
 * reads only while its window is open. */
bool listsWhilePlaying(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	MacroToolViewModel macros(d, roll, session);
	HexEditorViewModel hex(d, session);
	std::string error;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-lists-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	session.cacheFolder.set((dir / "cache").string());
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	auto named = [](ViewModel &vm, const std::string &name) -> RowModel * {
		for (const auto &r : vm.rowLists())
			if (r.name == name) return r.model;
		return nullptr;
	};
	RowModel *const lists[] = {named(roll, "history"), named(roll, "markers"), named(macros, "zones"), named(hex, "lines")};
	const char *const names[] = {"the undo history", "the markers", "the macro zones", "the Hex Editor's lines"};
	int resets[4] = {}, changes[4] = {};
	std::vector<Connection> watches;
	for (int i = 0; i < 4; i++)
	{
		CHECK(lists[i] != nullptr);
		if (lists[i] == nullptr) return true;
		watches.push_back(lists[i]->reset.connect([&resets, i] { resets[i]++; }));
		watches.push_back(lists[i]->changed.connect([&changes, i](int64_t, int64_t) { changes[i]++; }));
	}
	/* the window closed: the Hex Editor reads nothing as frames run (once
	 * the read a game's opening asks for is done) */
	session.run("play", {}, error);
	CHECK(d.until([&] { return session.frame.get() >= 5; }, 20));
	resets[3] = changes[3] = 0;
	CHECK(d.until([&] { return session.frame.get() >= 15; }, 20));
	session.run("pause", {}, error);
	CHECK(d.until([&] { return !session.running.get(); }, 10));
	CHECK(changes[3] == 0 && resets[3] == 0);
	/* open: read after each frame; and a first stretch played, whose
	 * first frame starts a step of its own (as many steps as before no more) */
	hex.watching.set(true);
	session.run("play", {}, error);
	CHECK(d.until([&] { return session.frame.get() >= 15; }, 20));
	for (int i = 0; i < 4; i++) resets[i] = changes[i] = 0;
	const int64_t from = session.frame.get();
	CHECK(d.until([&] { return session.frame.get() >= from + 30; }, 20));
	session.run("pause", {}, error);
	CHECK(d.until([&] { return !session.running.get(); }, 10));
	for (int i = 0; i < 4; i++)
	{
		if (resets[i] != 0 || changes[i] == 0) std::printf("FAIL %s: %d resets, %d changes in 30 frames\n", names[i], resets[i], changes[i]);
		CHECK(resets[i] == 0 && changes[i] > 0);
	}
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	fs::remove_all(dir, ec);
	return true;
}

/* A core that mixes its sound at 48000 Hz is heard at 44100 (issue 372):
 * each frame hands the speakers 44100/48000 of what the core made, so the
 * sound keeps its pitch and nothing runs ahead to be dropped. The window
 * had played every sample as if at 44100, a semitone and a half low. */
bool soundRate(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	if (fs::file_size(package, ec) == 0 || ec)
	{
		std::printf("SKIP the sound rate: no package that mixes at 48000 Hz\n");
		return true;
	}
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	std::string error;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-rate-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	session.cacheFolder.set((dir / "cache").string());
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	if (session.sound.get() == "Sound on")
	{
		const int64_t f0 = session.frame.get(), q0 = session.soundQueued.get(), d0 = session.soundDropped.get();
		session.run("play", {}, error);
		CHECK(d.until([&] { return session.frame.get() >= f0 + 120; }, 20));
		session.run("pause", {}, error);
		CHECK(d.until([&] { return !session.running.get(); }, 5));
		/* the last frames' sound is sent after them: waited for until the count stops
		 * moving, not slept for (a slower runner, an Intel Mac on CI, was a frame short) */
		for (int64_t last = -1, i = 0; i < 25 && session.soundQueued.get() != last; i++)
		{
			last = session.soundQueued.get();
			d.until([] { return false; }, 0.2);
		}
		/* what the frames made at 44100 Hz: sent to the speakers, or dropped
		 * because the device had fallen behind (a busy CI Mac's silent device
		 * does, by a frame's worth: the conversion is what is measured here) */
		const int64_t dropped = session.soundDropped.get() - d0;
		const int64_t frames = session.frame.get() - f0, pairs = session.soundQueued.get() - q0 + dropped;
		const double each = frames > 0 ? static_cast<double>(pairs) / static_cast<double>(frames) : 0.0;
		std::printf("a 48000 Hz core: %.1f sample pairs a frame reach the speakers (the core makes 735), %lld dropped\n",
			each, static_cast<long long>(dropped));
		CHECK(std::fabs(each - 735.0 * 44100.0 / 48000.0) < 4.0);
	}
	else
		std::printf("SKIP the sound rate: %s\n", session.sound.get().c_str());
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	fs::remove_all(dir, ec);
	return true;
}

bool squarePixels(const char *declared, const char *square, const char *rom)
{
	const int before = failures;
	std::FILE *f = std::fopen(square, "rb");
	if (f == nullptr || std::fgetc(f) == EOF)
	{
		if (f != nullptr) std::fclose(f);
		std::printf("square pixels: SKIPPED (no package)\n");
		return true;
	}
	std::fclose(f);
	auto shapeOf = [&](const char *package) {
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		session.turboSeek.set(true);
		std::string error;
		openGame(session, package, std::string(rom), error);
		d.until([&] { return session.isOpen.get(); }, 60);
		session.run("frameAdvance", {}, error);
		Picture::Frame frame;
		d.until([&] { return session.screen.takeIfNewer(0, frame) && frame.width > 0; }, 20);
		session.run("close", {}, error);
		d.until([&] { return !session.isOpen.get(); }, 20);
		return frame;
	};
	const Picture::Frame squareFrame = shapeOf(square), declaredFrame = shapeOf(declared);
	std::printf("square pixels: %d wide, shown %gx%g; declared 256x240: %d wide, shown %gx%g\n", squareFrame.width,
		squareFrame.shownWidth, squareFrame.shownHeight, declaredFrame.width, declaredFrame.shownWidth, declaredFrame.shownHeight);
	/* drawn 128x120 in room for 320x120: shown 128x120, not 320:120 */
	CHECK(squareFrame.width == 128 && squareFrame.shownWidth == 128 && squareFrame.shownHeight == 120);
	/* a declared size is the size it is shown at, whatever its picture's (issue 414) */
	CHECK(declaredFrame.shownWidth == 256 && declaredFrame.shownHeight == 240);
	return failures == before;
}

/* TAStudio's side as Chimera's (2026-10-25): Turbo seek off, Chimera's first
 * choice, plays a seek past the greenzone at the machine's own speed and stops
 * on the frame, while one inside it is at once; on, every seek is at once. A
 * marker moves to another frame, not onto one that has a marker, and the run's
 * own do not move; a branch dragged by its number changes places with another,
 * the branch loaded staying the one loaded; a frame's zone colours the lists */
bool tastudioPanel(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const int before = failures;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-panel-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	std::string error;
	/* this test times a played seek: Turbo seek, on by default since issue 738, is turned off */
	session.turboSeek.set(false);
	/* off until asked, as Chimera's TAStudio had it (issue 426) */
	CHECK(!session.autoRestore.get());
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	const fs::path project = dir / "panel.chimeraProject";
	session.run("saveProject", {project.string()}, error);
	CHECK(d.until([&] { return session.hasProject.get() && session.projectPath.get() == project.string(); }, 20));
	CHECK(roll.run("fill", {int64_t{150}}, error).has_value());
	auto seconds = [](std::chrono::steady_clock::time_point since) {
		return std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count();
	};
	/* past the greenzone: played, about a second for sixty frames */
	auto started = std::chrono::steady_clock::now();
	CHECK(session.run("seek", {int64_t{60}}, error).has_value());
	CHECK(d.until([&] { return session.seekingTo.get() == 60 && session.running.get(); }, 5));
	CHECK(d.until([&] { return session.frame.get() == 60 && !session.running.get() && session.seekingTo.get() == -1; }, 20));
	const double played = seconds(started);
	/* inside it: at once, with nothing played */
	started = std::chrono::steady_clock::now();
	CHECK(session.run("seek", {int64_t{20}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 20 && !session.running.get(); }, 20));
	const double inside = seconds(started);
	CHECK(session.seekingTo.get() == -1);
	/* Turbo seek on: past the greenzone at once too */
	session.turboSeek.set(true);
	started = std::chrono::steady_clock::now();
	CHECK(session.run("seek", {int64_t{140}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 140 && !session.running.get(); }, 20));
	const double turbo = seconds(started);
	std::printf("panel: a seek of 60 frames played in %.2f s, one inside the greenzone %.2f s, 80 frames with Turbo seek %.2f s\n",
		played, inside, turbo);
	CHECK(played > 0.6 && inside < 0.5 && turbo < 0.5);
	/* the columns headed as Chimera's: the package's header for a button, else its letter */
	RowModel *frames = nullptr;
	for (const auto &r : roll.rowLists())
		if (r.name == "frames") frames = r.model;
	CHECK(frames != nullptr);
	auto headerOf = [&](const std::string &button) {
		for (int32_t c = 0; frames != nullptr && c < frames->columnCount(); c++)
			if (frames->columnName(c) == button) return frames->columnShortName(c);
		return std::string("?");
	};
	CHECK(headerOf("P1 Up") == "U" && headerOf("P1 Select") == "SEL" && headerOf("P1 Start") == "S");
	/* a frame's zone: run (green or lag) or not yet */
	std::string zone;
	CHECK(fromValue(roll.run("zoneOf", {int64_t{10}}, error).value_or(Value()), zone) && (zone == "green" || zone == "lag"));
	CHECK(fromValue(roll.run("zoneOf", {int64_t{149}}, error).value_or(Value()), zone) && zone.empty());
	/* markers: moved, not onto another, the run's own not at all */
	RowModel *markers = nullptr;
	for (const auto &r : roll.rowLists())
		if (r.name == "markers") markers = r.model;
	CHECK(markers != nullptr);
	auto markerAt = [&](int64_t frame) {
		for (int64_t i = 0; markers != nullptr && i < markers->rowCount(); i++)
		{
			int64_t f = -1;
			if (fromValue(markers->cell(i, 0), f) && f == frame) return true;
		}
		return false;
	};
	CHECK(roll.run("addMarker", {int64_t{5}, std::string("five")}, error).has_value());
	CHECK(roll.run("addMarker", {int64_t{9}, std::string("nine")}, error).has_value());
	CHECK(roll.run("moveMarker", {int64_t{5}, int64_t{7}}, error).has_value() && markerAt(7) && !markerAt(5));
	CHECK(!roll.run("moveMarker", {int64_t{7}, int64_t{9}}, error) && error == "frame 9 has a marker already" && markerAt(7));
	CHECK(!roll.run("moveMarker", {int64_t{0}, int64_t{3}}, error) && error == "frame 0's marker is the run's own: it cannot be moved");
	/* Chimera's right-button drags on the frame numbers, each one undo step: frames
	 * 30, 31, 32 hold buttons 0, 1, 2, and 33 and on nothing */
	CHECK(frames != nullptr);
	auto held = [&](int64_t frame) {
		int mask = 0;
		for (int32_t b = 0; b < 3; b++)
		{
			bool on = false;
			if (frames != nullptr && fromValue(frames->cell(frame, b), on) && on) mask |= 1 << b;
		}
		return mask;
	};
	for (int64_t b = 0; b < 3; b++) CHECK(roll.run("paint", {30 + b, 30 + b, b, true}, error).has_value());
	CHECK(held(30) == 1 && held(31) == 2 && held(32) == 4 && held(33) == 0);
	RowModel *history = nullptr;
	for (const auto &r : roll.rowLists())
		if (r.name == "history") history = r.model;
	CHECK(history != nullptr);
	const int64_t steps = history != nullptr ? history->rowCount() : 0;
	auto lastStep = [&] {
		std::string name;
		if (history != nullptr && history->rowCount() > 0) fromValue(history->cell(history->rowCount() - 1, 0), name);
		return name;
	};
	auto drag = [&](int64_t from, bool ctrl, bool shift, bool alt, std::vector<int64_t> to) {
		bool on = false;
		fromValue(roll.run("rightDragStart", {from, ctrl, shift, alt}, error).value_or(Value()), on);
		for (int64_t t : to) roll.run("rightDragTo", {t}, error);
		roll.run("rightDragEnd", {}, error);
		return on;
	};
	/* Shift: the input pressed on extended over the frames passed */
	CHECK(drag(30, false, true, false, {31, 32, 33}));
	CHECK(held(30) == 1 && held(31) == 1 && held(32) == 1 && held(33) == 1 && held(34) == 0);
	CHECK(history->rowCount() == steps + 1 && lastStep() == "Right-Click Edit: Extend Input");
	CHECK(roll.run("undo", {}, error).has_value() && held(31) == 2 && held(32) == 4 && held(33) == 0);
	/* Ctrl: a copy where the pointer is, the copy before it taken back as the drag goes on */
	CHECK(drag(30, true, false, false, {40, 41}));
	CHECK(held(30) == 1 && held(40) == 0 && held(41) == 1 && lastStep() == "Right-Click Edit: Copy");
	CHECK(roll.run("undo", {}, error).has_value() && held(41) == 0);
	/* Alt: moved, the frames between taking its place */
	CHECK(drag(32, false, false, true, {31, 30}));
	CHECK(held(30) == 4 && held(31) == 1 && held(32) == 2 && lastStep() == "Right-Click Edit: Move");
	CHECK(roll.run("undo", {}, error).has_value() && held(30) == 1 && held(31) == 2 && held(32) == 4);
	/* Ctrl and Shift: copies put in after it, as many as frames passed, fewer when the drag comes back */
	const int64_t length = roll.frameCount.get();
	CHECK(drag(30, true, true, false, {31, 32, 31}));
	CHECK(roll.frameCount.get() == length + 1 && held(30) == 1 && held(31) == 1 && held(32) == 2 && held(33) == 4);
	CHECK(lastStep() == "Right-Click Edit: Extend Input, Insert");
	CHECK(roll.run("undo", {}, error).has_value() && roll.frameCount.get() == length && held(31) == 2);
	/* no key held: no edit, and the menu opens instead */
	CHECK(!drag(30, false, false, false, {31}) && held(31) == 2);
	/* branches: dragged by the number into another's place */
	CHECK(branches.run("create", {std::string("first")}, error).has_value());
	CHECK(branches.run("create", {std::string("second")}, error).has_value());
	CHECK(d.until([&] { return branches.count.get() == 2; }, 10));
	const int64_t loaded = branches.current.get();
	CHECK(loaded == 1);
	CHECK(branches.run("swap", {int64_t{0}, int64_t{1}}, error).has_value());
	std::string list;
	CHECK(fromValue(branches.run("list", {}, error).value_or(Value()), list));
	CHECK(list.find("\tsecond\n") < list.find("\tfirst\n") && branches.current.get() == 0 && branches.selected.get() == 1);
	CHECK(!branches.run("swap", {int64_t{0}, int64_t{5}}, error));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	return failures == before;
}

/* A long seek's estimate (issue 595): where the replay sets off, how many
 * frames it runs, at what speed, and when that is long enough to ask */
void longSeekEstimate()
{
	using S = SessionViewModel;
	/* the machine between the state kept and the frame plays on from where it is */
	S::SeekCost c = S::seekCost(1000, 400, 100, true, 100.0);
	CHECK(c.from == 400 && c.frames == 600 && std::fabs(c.seconds - 6.0) < 1e-9);
	/* past the frame, before the state, or past an edit not gone back for: from the state */
	c = S::seekCost(1000, 2000, 100, true, 100.0);
	CHECK(c.from == 100 && c.frames == 900 && std::fabs(c.seconds - 9.0) < 1e-9);
	CHECK(S::seekCost(1000, 50, 100, true, 100.0).from == 100);
	CHECK(S::seekCost(1000, 400, 100, false, 100.0).from == 100);
	/* nothing kept: from frame 0; no speed known: no time */
	c = S::seekCost(1000, 400, -1, false, 0);
	CHECK(c.from == 0 && c.frames == 1000 && c.seconds == 0);
	/* the speed: with Turbo seek the replay's as measured, else the frames with
	 * pictures, else the machine's own rate; played, the machine's own rate at
	 * the speed asked for, no faster than its frames with pictures have run */
	CHECK(S::seekRate(true, 5000, 900, 60, 100, false) == 5000);
	CHECK(S::seekRate(true, 0, 900, 60, 100, false) == 900);
	CHECK(S::seekRate(true, 0, 0, 60, 100, false) == 60);
	CHECK(S::seekRate(true, 0, 0, 0, 100, false) == 60);
	CHECK(S::seekRate(false, 5000, 900, 60, 100, false) == 60);
	CHECK(S::seekRate(false, 5000, 900, 60, 200, false) == 120);
	CHECK(S::seekRate(false, 5000, 40, 60, 100, false) == 40);
	CHECK(S::seekRate(false, 5000, 900, 60, 100, true) == 900);
	/* more than ten seconds asks */
	CHECK(S::kLongSeekSeconds == 10.0 && !S::isLongSeek(10.0) && S::isLongSeek(10.01) && !S::isLongSeek(0));
	/* the setting at 0 never asks */
	CHECK(S::isLongSeek(3, 2) && !S::isLongSeek(1e9, 0));
	/* the dialog's numbers */
	CHECK(S::countText(0) == "0" && S::countText(999) == "999" && S::countText(1000) == "1,000" && S::countText(1234567) == "1,234,567");
	CHECK(S::durationText(7.4) == "7s" && S::durationText(65) == "1m 5s" && S::durationText(3725) == "1h 2m");
}

/* A long seek (user-decided, 2026-11-15, issue 595: "Warning first. Then a
 * dialog with a progress bar and, frames remaining, fps, and an estimate time
 * remaining. A cancel button to go back to where it started, as if nothing
 * had happened"). With nothing kept but frame 0, a seek the window asks for
 * far away asks first, with the estimate; no does nothing; yes goes, the
 * dialog told how far, a save made on the way; Cancel puts the machine (its
 * state byte for byte), the movie and the piano roll back. A script's seek
 * never asks. Going back with Turbo seek replays in pieces from frame 0;
 * played (Turbo seek off) it is estimated at the machine's own speed. A
 * branch with no state to load asks too, and its cancel puts the movie back. */
bool longSeek(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const int before = failures;
	std::error_code ec;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-long-seek-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	BranchesViewModel branches(d, inputs, session, roll);
	std::string error;
	session.cacheFolder.set((dir / "cache").string());
	/* the synthetic core replays tens of thousands of frames a second: here
	 * more than half a second is long */
	session.longSeekSecondsForTests(0.5);
	openGame(session, package, (dir / "walker.testrom").string(), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	const fs::path projectFile = dir / "walker.chimeraProject";
	CHECK(session.run("saveProject", {projectFile.string()}, error).has_value());
	CHECK(d.until([&] { return session.hasProject.get() && session.projectPath.get() == projectFile.string(); }, 20));
	const int64_t length = 150000;
	CHECK(roll.run("fill", {length}, error).has_value());
	CHECK(d.until([&] { return roll.frameCount.get() >= length; }, 20));
	/* the walker moves right now and then, so the machine differs from frame to frame there */
	for (const int64_t at : {int64_t{3100}, int64_t{20000}, int64_t{70000}, int64_t{100005}})
		CHECK(roll.run("paint", {at, at + 10, int64_t{3}, true}, error).has_value());
	/* nothing kept but frame 0: a far seek replays from there */
	session.greenzonePeriod.set(0);
	session.turboSeek.set(true);
	int cancels = 0;
	Connection cancelWatch = session.longSeekCancelled.connect([&] { cancels++; });
	auto quiet = [&](double seconds) { d.until([] { return false; }, seconds); };
	auto asked = [&] { return !session.longSeekQuestion.get().empty(); };
	/* The machine as a game reads it: every memory domain's bytes but the
	 * synthetic core's Mailbox, which counts what this session told the core
	 * and is in no state. (Not a state saved again: the sandbox keeps the
	 * pages the replay touched after a load, so the same machine saves a page
	 * longer, and the guest's dead stack holds the calls since.) */
	auto stateNow = [&] {
		std::vector<std::vector<uint8_t>> out;
		session.onMachineWait([&](ce_session *s) {
			for (int32_t i = 0; s != nullptr && i < ce_session_domain_count(s); i++)
			{
				if (std::string(ce_session_domain_name(s, i)) == "Mailbox") continue;
				std::vector<uint8_t> bytes(static_cast<size_t>(ce_session_domain_size(s, i)));
				ce_session_domain_read(s, i, 0, bytes.data(), static_cast<int64_t>(bytes.size()));
				out.push_back(std::move(bytes));
			}
		});
		return out;
	};

	/* a script's or an agent's seek never asks, however far: as it was */
	CHECK(session.run("seek", {int64_t{3000}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 3000 && session.seekingTo.get() == -1; }, 60));
	CHECK(!asked());
	/* the engine measured that replay */
	double replayFps = 0;
	session.onMachineWait([&](ce_session *s) {
		if (s != nullptr) replayFps = ce_session_measured_fps(s, 0);
	});
	std::printf("long seek: the synthetic core replays %.0f frames a second\n", replayFps);
	CHECK(replayFps > 1000);
	/* a short one the window asks for goes at once, unasked */
	CHECK(session.run("seekAsking", {int64_t{3100}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 3100 && roll.currentFrame.get() == 3100; }, 30));
	CHECK(!asked());

	/* TAStudio's setting at 0 (user-decided, 2026-11-15): none asks, and a
	 * far seek goes as before; Pause (Cancel Seek) stops it where it has got
	 * to, as it always did */
	session.longSeekAskSeconds.set(0);
	CHECK(session.run("seekAsking", {int64_t{100000}}, error).has_value());
	CHECK(d.until([&] { return session.seekingTo.get() == 100000 && session.frame.get() > 3200; }, 20));
	CHECK(!asked() && session.longSeekTo.get() == -1);
	CHECK(session.run("pause", {}, error).has_value());
	CHECK(d.until([&] { return session.seekingTo.get() == -1; }, 20));
	quiet(0.3);
	const int64_t pausedAt = session.frame.get();
	CHECK(pausedAt > 3200 && pausedAt < 100000 && !asked() && session.longSeekTo.get() == -1);
	session.longSeekSecondsForTests(0.5);
	/* The machine's state not fitting in memory (a stand-in that takes no
	 * more than a byte): a long seek goes as before issue 595, no question,
	 * no dialog, its progress in the status line, Pause stopping it (owner,
	 * 2026-11-15: "memory only, if it fits, otherwise behave as before") */
	session.longSeekMemoryForTests(1);
	CHECK(session.run("seekAsking", {int64_t{100000}}, error).has_value());
	CHECK(d.until([&] { return session.seekingTo.get() == 100000 && session.frame.get() > pausedAt + 100; }, 20));
	CHECK(!asked() && session.longSeekTo.get() == -1 && session.seekFrom.get() == pausedAt);
	CHECK(session.run("pause", {}, error).has_value());
	CHECK(d.until([&] { return session.seekingTo.get() == -1; }, 20));
	quiet(0.3);
	CHECK(!asked() && session.longSeekTo.get() == -1 && session.frame.get() > pausedAt + 100 && session.frame.get() < 100000);
	session.longSeekMemoryForTests(-1);
	CHECK(session.run("seek", {int64_t{3100}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 3100 && session.seekingTo.get() == -1; }, 30));

	/* the machine a frame on from there, to see it plays on the same after a cancel */
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 3101; }, 20));
	const auto nextState = stateNow();
	CHECK(session.run("seek", {int64_t{3100}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 3100 && session.seekingTo.get() == -1; }, 30));
	/* the roll as a window shows it: twenty frames in view, which follow the machine */
	roll.visibleFrames.set(20);
	roll.topFrame.set(3090);
	const auto startState = stateNow();
	const std::string startMovie = inputs.text();
	CHECK(!startState.empty() && !startState.front().empty() && startState != nextState);

	/* far: asked first, with the estimate, and nothing moves meanwhile */
	const int64_t far = 100000;
	CHECK(session.run("seekAsking", {far}, error).has_value());
	CHECK(d.until(asked, 30));
	std::printf("long seek: asked \"%s\"\n", session.longSeekQuestion.get().c_str());
	CHECK(session.askedSeekTo.get() == far && session.askedSeekFrom.get() == 3100 && session.askedSeekFrames.get() == far - 3100);
	CHECK(session.askedSeekSeconds.get() > 0.5 && session.longSeekQuestion.get().find("96,900 frames from frame 3,100") != std::string::npos);
	/* with Turbo seek on, nothing is said of it (issue 739) */
	CHECK(session.longSeekQuestion.get().find("Turbo seek") == std::string::npos);
	quiet(0.3);
	CHECK(session.frame.get() == 3100 && session.longSeekTo.get() == -1 && session.seekingTo.get() == -1);
	/* no: nothing happens */
	CHECK(session.run("answerLongSeek", {false}, error).has_value());
	quiet(0.5);
	CHECK(!asked() && session.frame.get() == 3100 && session.longSeekTo.get() == -1 && session.seekingTo.get() == -1);
	CHECK(stateNow() == startState);

	/* yes: it goes, the dialog told how far */
	CHECK(session.run("seekAsking", {far}, error).has_value());
	CHECK(d.until(asked, 30));
	CHECK(session.run("answerLongSeek", {true}, error).has_value());
	CHECK(d.until([&] { return session.longSeekTo.get() == far && !asked(); }, 10));
	CHECK(d.until([&] { return session.longSeekAt.get() > 13100; }, 30));
	std::printf("long seek: at frame %lld, %s to go, %s, %s left\n", static_cast<long long>(session.longSeekAt.get()),
		session.longSeekRemainingText.get().c_str(), session.longSeekSpeedText.get().c_str(), session.longSeekTimeText.get().c_str());
	CHECK(session.longSeekProgress.get() > 0 && session.longSeekProgress.get() < 1 && session.longSeekFps.get() > 0);
	CHECK(session.longSeekRemaining.get() == far - session.longSeekAt.get() && !session.longSeekTimeText.get().empty());
	/* the project saved while it runs: the machine's thread is answered between its pieces */
	session.status.set("");
	CHECK(session.run("saveProject", {}, error).has_value());
	int64_t runningWhenSaved = -2;
	CHECK(d.until([&] {
		if (session.status.get().rfind("Saved ", 0) != 0) return false;
		runningWhenSaved = session.longSeekTo.get();
		return true;
	}, 10));
	CHECK(runningWhenSaved == far);
	/* Cancel: as if nothing had happened */
	CHECK(session.run("cancelLongSeek", {}, error).has_value());
	CHECK(d.until([&] { return session.longSeekTo.get() == -1 && cancels == 1; }, 20));
	quiet(0.2);
	CHECK(session.frame.get() == 3100 && roll.currentFrame.get() == 3100 && roll.topFrame.get() == 3090);
	CHECK(inputs.text() == startMovie);
	CHECK(stateNow() == startState);
	CHECK(!session.running.get() && session.seekingTo.get() == -1);
	CHECK(session.status.get() == "Seek to frame 100,000 cancelled: back on frame 3,100");
	/* and on from there as before */
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 3101; }, 20));
	CHECK(stateNow() == nextState);

	/* left alone, it lands, as a seek does */
	CHECK(session.run("seekAsking", {far}, error).has_value());
	CHECK(d.until(asked, 30));
	CHECK(session.run("answerLongSeek", {true}, error).has_value());
	CHECK(d.until([&] { return session.longSeekTo.get() == far; }, 10));
	CHECK(d.until([&] { return session.longSeekTo.get() == -1 && session.frame.get() == far; }, 120));
	quiet(0.2);
	CHECK(session.frame.get() == far && cancels == 1);

	/* A script's seek going back with Turbo seek, never asked: in pieces from
	 * the state it restores, so the window is told of frames on the way and
	 * its progress counts from there. It set off from the frame the machine
	 * was on, past the target, and went the whole way in one call. */
	CHECK(session.run("seek", {int64_t{60000}}, error).has_value());
	int64_t onTheWay = -1, progressFrom = -1;
	CHECK(d.until([&] {
		const int64_t f = session.frame.get();
		if (f > 0 && f < 60000) onTheWay = f;
		if (session.seekingTo.get() == 60000) progressFrom = session.seekFrom.get();
		return f == 60000 && session.seekingTo.get() == -1;
	}, 60));
	std::printf("long seek: a seek back from %lld to 60000 was seen on frame %lld, its progress from frame %lld\n",
		static_cast<long long>(far), static_cast<long long>(onTheWay), static_cast<long long>(progressFrom));
	CHECK(onTheWay > 0 && progressFrom == 0 && !asked());
	CHECK(session.run("seek", {far}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == far && session.seekingTo.get() == -1; }, 60));

	/* Going back with Turbo seek, nothing kept on the way (the issue's own
	 * case): from frame 0, in pieces, its progress counted from there */
	const auto farState = stateNow();
	const int64_t back = 60000;
	CHECK(session.run("seekAsking", {back}, error).has_value());
	CHECK(d.until(asked, 30));
	CHECK(session.askedSeekFrom.get() == 0 && session.askedSeekFrames.get() == back);
	CHECK(session.run("answerLongSeek", {true}, error).has_value());
	CHECK(d.until([&] { return session.longSeekTo.get() == back && session.longSeekAt.get() > 10000; }, 30));
	CHECK(session.frame.get() < back && session.seekFrom.get() == 0 && session.seekingTo.get() == back);
	CHECK(session.run("cancelLongSeek", {}, error).has_value());
	CHECK(d.until([&] { return session.longSeekTo.get() == -1 && cancels == 2; }, 20));
	quiet(0.2);
	CHECK(session.frame.get() == far && stateNow() == farState);

	/* Turbo seek off: played at the machine's own speed, and estimated so */
	session.turboSeek.set(false);
	CHECK(session.run("seekAsking", {far + 100}, error).has_value());
	CHECK(d.until(asked, 30));
	std::printf("long seek: played, %lld frames asked about at %.2f s\n", static_cast<long long>(session.askedSeekFrames.get()),
		session.askedSeekSeconds.get());
	CHECK(session.askedSeekFrom.get() == far && session.askedSeekFrames.get() == 100);
	CHECK(session.askedSeekSeconds.get() > 1.5 && session.askedSeekSeconds.get() < 1.8);
	/* Turbo seek off: the question says where it is and how long the seek would take with it, at the
	 * speed the machine replayed at (issue 739); the question itself is as before */
	std::printf("long seek: asked \"%s\"\n", session.longSeekQuestion.get().c_str());
	{
		const std::string q = session.longSeekQuestion.get();
		const std::string start = "Going to frame 100,100 replays 100 frames from frame 100,000, as nothing nearer to it is kept. At ";
		const std::string note = ".\n\nTurbo seek is off. With Turbo seek on (in TAStudio's Playback box), this seek would take about ";
		const std::string end = ", as no frame is drawn on the way.\n\nGo there now?";
		CHECK(q.rfind(start, 0) == 0 && q.find(note) != std::string::npos && q.size() > end.size() &&
			q.compare(q.size() - end.size(), end.size(), end) == 0);
	}
	CHECK(session.run("answerLongSeek", {true}, error).has_value());
	CHECK(d.until([&] { return session.longSeekTo.get() == far + 100 && session.running.get(); }, 10));
	CHECK(d.until([&] { return session.longSeekAt.get() > far + 20; }, 10));
	quiet(0.3);
	std::printf("long seek: played at %.1f frames a second\n", session.longSeekFps.get());
	CHECK(session.longSeekFps.get() > 20 && session.longSeekFps.get() < 100);
	CHECK(session.run("cancelLongSeek", {}, error).has_value());
	CHECK(d.until([&] { return session.longSeekTo.get() == -1 && cancels == 3; }, 20));
	quiet(0.2);
	CHECK(session.frame.get() == far && !session.running.get() && stateNow() == farState);
	session.turboSeek.set(true);

	/* a branch with no state to load: the person's load asks first, and cancelled puts the run back */
	const int64_t madeBefore = branches.made.get();
	CHECK(branches.run("create", {std::string("far")}, error).has_value());
	CHECK(d.until([&] { return branches.count.get() == 1 && branches.made.get() == madeBefore + 1; }, 20));
	quiet(0.2);
	for (const auto &e : fs::recursive_directory_iterator(dir / "cache", ec))
		if (e.path().extension() == ".state") fs::remove(e.path(), ec);
	CHECK(session.run("seek", {int64_t{1000}}, error).has_value());
	CHECK(d.until([&] { return session.frame.get() == 1000; }, 30));
	/* an input changed at frame 500: the branch's movie parts from this one there */
	roll.run("toggle", {int64_t{500}, int64_t{0}}, error);
	CHECK(d.until([&] { return session.frame.get() == 500; }, 30));
	quiet(0.2);
	const std::string movieBefore = inputs.text();
	const auto stateBefore = stateNow();
	const int64_t currentBefore = branches.current.get(), loadsBefore = branches.loads.get();
	const std::string undoBefore = branches.undoText.get();
	CHECK(branches.run("loadWithWarning", {int64_t{0}}, error).has_value());
	CHECK(d.until(asked, 30));
	std::printf("long seek: asked \"%s\"\n", session.longSeekQuestion.get().c_str());
	CHECK(session.askedSeekTo.get() == far && session.askedSeekFrom.get() == 500);
	/* the frames counted in a sentence of their own (issue 739); a branch always replays as a turbo
	 * seek, so nothing is said of Turbo seek */
	CHECK(session.longSeekQuestion.get().find("from frame 500 to frame 100,000. That is 99,500 frames in all. At ") != std::string::npos);
	CHECK(session.longSeekQuestion.get().find("Turbo seek") == std::string::npos);
	CHECK(session.run("answerLongSeek", {false}, error).has_value());
	quiet(0.5);
	CHECK(inputs.text() == movieBefore && session.frame.get() == 500 && branches.current.get() == currentBefore && branches.loads.get() == loadsBefore);
	CHECK(branches.undoText.get() == undoBefore && stateNow() == stateBefore);
	CHECK(branches.run("loadWithWarning", {int64_t{0}}, error).has_value());
	CHECK(d.until(asked, 30));
	CHECK(session.run("answerLongSeek", {true}, error).has_value());
	CHECK(d.until([&] { return session.longSeekTo.get() == far && session.longSeekAt.get() > 10500; }, 30));
	CHECK(inputs.text() != movieBefore);
	CHECK(session.run("cancelLongSeek", {}, error).has_value());
	CHECK(d.until([&] { return session.longSeekTo.get() == -1 && cancels == 4; }, 20));
	quiet(0.3);
	CHECK(inputs.text() == movieBefore && session.frame.get() == 500 && stateNow() == stateBefore);
	CHECK(branches.current.get() == currentBefore && branches.loads.get() == loadsBefore && branches.undoText.get() == undoBefore);
	CHECK(branches.status.get() == "Branch Load canceled");
	/* yes, left alone: loaded */
	CHECK(branches.run("loadWithWarning", {int64_t{0}}, error).has_value());
	CHECK(d.until(asked, 30));
	CHECK(session.run("answerLongSeek", {true}, error).has_value());
	CHECK(d.until([&] { return branches.loads.get() == loadsBefore + 1; }, 120));
	CHECK(session.frame.get() == far && branches.current.get() == 0 && inputs.text() != movieBefore && cancels == 4);
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	fs::remove_all(dir, ec);
	return failures == before;
}

/* A machine a GPU drew keeps no greenzone past its session unless its package
 * says its states load in a later one, and it went without a word: the
 * project opened at frame 0 with its budget unused, as if it kept nothing. It
 * is said as the project closes and when it opens again (user-decided,
 * 2026-11-16). The synthetic core takes the GPU bridge only when the computer
 * gives Chimera a GL context; without one this says SKIP. */
/* A core's own window (issue 610): the synthetic core's "monitor", whose
 * design is QML in its package and whose view model is the core. The window
 * reads what the core answers after each frame, a change goes to the core,
 * and the core holds its frame at an instruction until Step or Continue -
 * Chimera's own windows still reading the machine meanwhile, no state saved,
 * and a close going through the hold. */
bool coreWindows(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	const int before = failures;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-core-windows-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	std::string error;
	session.cacheFolder.set((dir / "cache").string());
	const fs::path file = dir / "walker.chimeraProject";
	gameProject(package, (dir / "walker.testrom").string(), file);
	session.run("openProject", {file.string(), std::string(package)}, error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	/* the package's window, named in the language in use, for the core that answers for it */
	CHECK(d.until([&] { return session.coreWindows.get() != "[]"; }, 10));
	{
		json::Json list;
		std::string why;
		/* its own, then miniBox's ready-made ones for what it exports */
		CHECK(json::parse(session.coreWindows.get(), list, why) && list.items.size() == 5);
		const json::Json *id = list.items.empty() ? nullptr : list.items[0].find("id");
		const json::Json *menu = list.items.empty() ? nullptr : list.items[0].find("menu");
		const json::Json *qml = list.items.empty() ? nullptr : list.items[0].find("qml");
		CHECK(id != nullptr && id->text == "monitor");
		CHECK(menu != nullptr && menu->text == "Synth Monitor");
		CHECK(qml != nullptr && qml->text == "windows/Monitor.qml");
	}
	/* one the package does not declare is refused, said */
	CHECK(session.openCoreWindow("nothing", error) == nullptr && !error.empty());
	error.clear();
	auto vm = session.openCoreWindow("monitor", error);
	CHECK(vm != nullptr && error.empty());
	if (vm == nullptr)
	{
		std::printf("coreWindows: %s\n", error.c_str());
		return false;
	}
	auto value = [&](const char *name) { return vm->get(name).value_or(Value{}); };
	auto number = [&](const char *name) {
		const Value v = value(name);
		const int64_t *i = std::get_if<int64_t>(&v);
		return i != nullptr ? *i : INT64_MIN;
	};
	auto text = [&](const char *name) {
		const Value v = value(name);
		const std::string *t = std::get_if<std::string>(&v);
		return t != nullptr ? *t : std::string();
	};
	auto isHeld = [&] { const Value v = value("held"); return std::get_if<bool>(&v) != nullptr && std::get<bool>(v); };
	/* what the core described, filled from its first answer */
	CHECK(d.until([&] { return text("registers").rfind("R0=", 0) == 0; }, 10));
	CHECK(number("stopAt") == -1 && !isHeld());
	const auto &lists = vm->rowLists();
	CHECK(lists.size() == 1 && lists[0].name == "ram" && lists[0].model->columnCount() == 2);
	CHECK(lists.size() == 1 && lists[0].model->rowCount() == 16);
	/* asked again after a frame: the registers move */
	const std::string atStart = text("registers");
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.frame.get() == 1 && text("registers") != atStart; }, 20));
	CHECK(!session.held.get());
	/* miniBox's ready-made windows, the core's now (Chimera has none of its
	 * own): built on the exports the synthetic core has */
	{
		auto pump = [&](int frames) {
			const int64_t to = session.frame.get() + frames;
			for (int i = 0; i < frames; i++) session.run("frameAdvance", {}, error);
			return d.until([&] { return session.frame.get() == to; }, 20);
		};
		auto cellText = [](const RowModel &m, int64_t row, int32_t column) {
			const Value v = m.cell(row, column);
			const std::string *t = std::get_if<std::string>(&v);
			return t != nullptr ? *t : std::string();
		};
		/* CPU Registers: the registers as a list, one set by name in hexadecimal */
		auto regs = session.openCoreWindow("kit.registers", error);
		CHECK(regs != nullptr);
		if (regs != nullptr)
		{
			const RowModel &rows = *regs->rowLists().at(0).model;
			CHECK(d.until([&] { return rows.rowCount() == 10; }, 10));
			CHECK(regs->run("set", {std::string("R1"), std::string("1F")}, error).has_value());
			CHECK(d.until([&] {
				for (int64_t r = 0; r < rows.rowCount(); r++)
					if (cellText(rows, r, 0) == "R1") return cellText(rows, r, 1) == "0000001F";
				return false;
			}, 10));
			int64_t cycles = 0;
			bool hasCycles = false;
			bool seen = false;
			for (const auto &r : session.readRegisters(cycles, hasCycles)) seen = seen || (r.name == "R1" && r.value == 0x1F);
			CHECK(seen);
		}
		/* Export Save Data: the two save files the core holds, as one zip */
		auto saves = session.openCoreWindow("kit.savedata", error);
		CHECK(saves != nullptr);
		if (saves != nullptr)
		{
			auto prop = [&](const char *name) { return saves->get(name).value_or(Value{}); };
			CHECK(d.until([&] { const Value v = prop("count"); return std::get_if<int64_t>(&v) != nullptr && std::get<int64_t>(v) == 2; }, 10));
			const fs::path zip = dir / "saves.zip";
			saves->giveFile("export", CoreWindowViewModel::Write, zip.string());
			CHECK(d.until([&] { const Value v = prop("last"); return std::get_if<std::string>(&v) != nullptr && std::get<std::string>(v) == "saves.zip"; }, 10));
			std::ifstream in(zip, std::ios::binary);
			const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			CHECK(bytes.rfind("PK\x03\x04", 0) == 0 && bytes.find("card/slot1.sav") != std::string::npos &&
				bytes.find("notes.txt") != std::string::npos && bytes.find("PK\x05\x06") != std::string::npos);
			/* the core serves its files 7 bytes at a time: the note, 20 bytes,
			 * is whole in the zip (its entries are stored as they are) */
			CHECK(bytes.find("gridWalker was here\n") != std::string::npos);
		}
		/* Trace Logger: lines as frames run, and a log file added to after every frame until let go */
		auto trace = session.openCoreWindow("kit.trace", error);
		CHECK(trace != nullptr);
		if (trace != nullptr)
		{
			const RowModel &lines = *trace->rowLists().at(0).model;
			CHECK(trace->run("start", {}, error).has_value());
			CHECK(pump(2));
			CHECK(d.until([&] { return lines.rowCount() > 10; }, 10));
			const fs::path log = dir / "trace.log";
			trace->keepFile("log", log.string());
			CHECK(pump(2));
			std::error_code ec;
			CHECK(d.until([&] { return fs::file_size(log, ec) > 1000; }, 10));
			const auto grown = fs::file_size(log, ec);
			CHECK(pump(1));
			CHECK(d.until([&] { return fs::file_size(log, ec) > grown; }, 10));
			trace->releaseFile("log");
			CHECK(trace->run("stopLog", {}, error).has_value());
			CHECK(trace->run("stop", {}, error).has_value());
			d.until([] { return false; }, 0.2);
			const auto stopped = fs::file_size(log, ec);
			CHECK(pump(2));
			d.until([] { return false; }, 0.2);
			CHECK(fs::file_size(log, ec) == stopped);
			std::ifstream in(log);
			std::string first;
			std::getline(in, first);
			CHECK(first.rfind("Where:", 0) == 0);
		}
		/* Surface Viewer: the core's own picture, drawn as it is */
		auto surfaces = session.openCoreWindow("kit.surfaces", error);
		CHECK(surfaces != nullptr);
		if (surfaces != nullptr)
		{
			CHECK(pump(1));
			CHECK(surfaces->pictures().size() == 1);
			if (surfaces->pictures().size() == 1)
			{
				const Picture &pic = *surfaces->pictures()[0].picture;
				Picture::Frame got;
				CHECK(d.until([&] { return pic.takeIfNewer(0, got) && got.width == 64 && got.height == 64; }, 10));
			}
		}
		for (const char *w : {"kit.registers", "kit.savedata", "kit.trace", "kit.surfaces"}) session.closeCoreWindow(w);
	}
	/* a change goes to the core, and comes back in its answer */
	std::string setError;
	CHECK(vm->set("stopAt", int64_t{0}, setError));
	CHECK(d.until([&] { return number("stopAt") == 0; }, 10));
	/* a file of the computer only as the person picked it in Chimera's
	 * dialog: given to the core for one request, which reads it or writes
	 * it, and knows its name but not where it is (owner, 2026-11-17) */
	{
		const fs::path given = dir / "symbols.txt", written = dir / "out" / "regs.txt";
		fs::create_directories(written.parent_path());
		std::ofstream(given, std::ios::binary) << "FIRST LINE\nsecond\n";
		vm->giveFile("load", CoreWindowViewModel::Read, given.string());
		CHECK(d.until([&] { return text("lastFile") == "read symbols.txt: 18 bytes, FIRST LINE"; }, 10));
		vm->giveFile("save", CoreWindowViewModel::Write, written.string());
		CHECK(d.until([&] { return text("lastFile") == "wrote regs.txt"; }, 10));
		std::ifstream back(written, std::ios::binary);
		const std::string got((std::istreambuf_iterator<char>(back)), std::istreambuf_iterator<char>());
		CHECK(got.rfind("PC ", 0) == 0 && got.find("\nR7 ") != std::string::npos);
		/* one that is not there is said, and nothing else changes */
		vm->giveFile("load", CoreWindowViewModel::Read, (dir / "none.txt").string());
		CHECK(d.until([&] { return !vm->coreError.get().empty(); }, 10));
		CHECK(text("lastFile") == "wrote regs.txt");
	}
	/* the next frame played holds at the instruction at 0, the core's window
	 * and Chimera's status say so, and the frame is not over */
	const int64_t heldAt = session.frame.get();
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.held.get() && isHeld(); }, 20));
	CHECK(number("pc") == 0 && number("heldCount") == 1);
	CHECK(session.status.get().find("Synth holds the frame") != std::string::npos);
	int64_t engineFrame = -1;
	int32_t heldThere = 0;
	const uint8_t *state = reinterpret_cast<const uint8_t *>(1);
	std::string stateError;
	/* Chimera's own windows still read the machine, and no state is taken part way through */
	int64_t cycles = 0;
	bool hasCycles = false;
	CHECK(!session.readRegisters(cycles, hasCycles).empty());
	session.onMachineWait([&](ce_session *s) {
		engineFrame = ce_session_frame(s);
		heldThere = ce_session_held(s);
		uint64_t len = 0;
		state = ce_session_save_state(s, &len);
		const char *e = ce_session_last_error(s);
		stateError = e != nullptr ? e : "";
	});
	CHECK(heldThere == 1 && state == nullptr);
	CHECK(stateError.find("holds its frame") != std::string::npos);
	/* Step: one instruction on, held again there */
	CHECK(vm->run("step", {}, error).has_value());
	CHECK(d.until([&] { return isHeld() && number("heldCount") == 2; }, 20));
	CHECK(number("pc") != 0);
	CHECK(session.held.get());
	/* Continue: the frame goes on to its end */
	CHECK(vm->run("continue", {}, error).has_value());
	CHECK(d.until([&] { return !session.held.get() && !isHeld() && session.frame.get() == heldAt + 1; }, 20));
	CHECK(engineFrame == heldAt);
	/* held again, and the project closed through the hold: the frame ends,
	 * the machine goes, and the window with it */
	bool closedSaid = false;
	auto watch = session.coreWindowsClosed.connect([&] { closedSaid = true; });
	session.run("frameAdvance", {}, error);
	CHECK(d.until([&] { return session.held.get(); }, 20));
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 30));
	CHECK(d.until([&] { return closedSaid && session.coreWindows.get() == "[]" && !session.held.get(); }, 10));
	std::error_code ec;
	fs::remove_all(dir, ec);
	return failures == before;
}

bool greenzoneNotKept(const char *package, const char *rom, const char *keptPackage)
{
	namespace fs = std::filesystem;
	const int before = failures;
	std::error_code ec;
	if (fs::file_size(keptPackage, ec) == 0 || ec)
	{
		std::printf("SKIP greenzoneNotKept: no %s\n", keptPackage);
		return true;
	}
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-not-kept-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	PianoRollViewModel roll(d, inputs, session);
	std::string error;
	const fs::path cache = dir / "cache";
	session.cacheFolder.set(cache.string());
	/* a project of the game with a hardware renderer, as Chimera saves one */
	auto gpuProject = [&](const char *pkg, const fs::path &file) {
		gameProject(pkg, (dir / "walker.testrom").string(), file);
		const char *err = nullptr;
		ce_project *p = ce_project_open(file.string().c_str(), &err);
		CHECK(p != nullptr);
		if (p == nullptr) return;
		uint64_t len = 0;
		const char *was = ce_project_settings_text(p, &len);
		json::Json settings;
		std::string why;
		if (was == nullptr || !json::parse(std::string_view(was, static_cast<size_t>(len)), settings, why) || settings.kind != json::Json::Kind::Object)
		{
			settings = json::Json();
			settings.kind = json::Json::Kind::Object;
		}
		settings.members.emplace_back("renderer", json::Json::string("opengl-hw"));
		CHECK(ce_project_set_settings_text(p, json::write(settings).c_str(), &err) == 0);
		CHECK(ce_project_save(p, file.string().c_str(), &err) == 0);
		ce_project_free(p);
	};
	auto openIt = [&](const fs::path &file, const char *pkg) {
		session.run("openProject", {file.string(), std::string(pkg)}, error);
		return d.until([&] { return session.isOpen.get() && session.projectPath.get() == file.string(); }, 60);
	};
	auto gpuDrew = [&] {
		bool drew = false;
		session.onMachineWait([&](ce_session *s) { drew = s != nullptr && ce_session_gpu_drew(s) != 0; });
		return drew;
	};
	/* played to a frame and saved (a close keeps no states for input the
	 * project's file does not hold) */
	auto playTo = [&](int64_t end, const fs::path &file) {
		CHECK(roll.run("fill", {end}, error).has_value());
		CHECK(d.until([&] { return roll.frameCount.get() >= end; }, 20));
		session.run("seek", {end}, error);
		CHECK(d.until([&] { return session.frame.get() == end; }, 60));
		session.run("saveProject", {std::string()}, error);
		CHECK(d.until([&] { return session.status.get().rfind("Saved " + file.string(), 0) == 0; }, 20));
		int64_t states = 0;
		session.onMachineWait([&](ce_session *s) { states = s != nullptr ? ce_session_greenzone_count(s) : 0; });
		CHECK(states > 1);
	};
	auto closeIt = [&] {
		session.run("close", {}, error);
		return d.until([&] { return !session.isOpen.get(); }, 30);
	};
	const std::string closedNotKept = "Closed. The greenzone was not kept: a graphics card drew this game";
	const std::string openedNotKept = "The greenzone was not kept when this project last closed: a graphics card drew the game";
	auto says = [&](const std::string &start) { return session.status.get().rfind(start, 0) == 0; };

	const fs::path drawn = dir / "drawn" / "walker.chimeraProject";
	gpuProject(package, drawn);
	CHECK(openIt(drawn, package));
	if (!gpuDrew())
	{
		std::printf("SKIP greenzoneNotKept: no GL context here, so no GPU drew the synthetic core\n");
		closeIt();
		ce_gl_request(0);
		fs::remove_all(dir, ec);
		return failures == before;
	}
	const fs::path drawnCache = cache / session.projectId.get();
	CHECK(!session.projectId.get().empty());
	playTo(300, drawn);
	/* closed: the greenzone goes, and the status line says why */
	CHECK(closeIt());
	CHECK(d.until([&] { return says(closedNotKept); }, 10));
	CHECK(!fs::exists(drawnCache / "history.bin") && fs::exists(drawnCache / "history-not-kept.txt"));
	/* opened again: nothing past frame 0, and the status line says why */
	CHECK(openIt(drawn, package));
	CHECK(d.until([&] { return says(openedNotKept); }, 10));
	CHECK(session.greenEnd.get() == 0);
	/* closed with nothing past frame 0 to lose: closed, and no more said */
	CHECK(closeIt());
	CHECK(d.until([&] { return session.status.get() == "Closed"; }, 10));
	CHECK(!fs::exists(drawnCache / "history-not-kept.txt"));
	CHECK(openIt(drawn, package));
	d.until([] { return false; }, 0.2);
	CHECK(!says(openedNotKept));
	CHECK(closeIt());

	/* a package that says its states outlive the session: kept, and not a word */
	const fs::path kept = dir / "kept" / "walker.chimeraProject";
	gpuProject(keptPackage, kept);
	CHECK(openIt(kept, keptPackage));
	CHECK(gpuDrew());
	const fs::path keptCache = cache / session.projectId.get();
	playTo(300, kept);
	CHECK(closeIt());
	CHECK(d.until([&] { return session.status.get() == "Closed"; }, 10));
	CHECK(d.until([&] { return fs::exists(keptCache / "history.bin"); }, 30));
	CHECK(!fs::exists(keptCache / "history-not-kept.txt"));
	CHECK(openIt(kept, keptPackage));
	CHECK(d.until([&] { return session.greenEnd.get() > 0; }, 20));
	CHECK(!says(openedNotKept));
	CHECK(closeIt());
	ce_gl_request(0);
	fs::remove_all(dir, ec);
	return failures == before;
}

/* A project played, closed, changed and opened again, for the checks of which
 * movie its stored greenzone was made from (historyOfItsMovie). What the
 * machine is checked against is another machine of its own with no greenzone,
 * which plays the rows from frame 0. */
struct HistoryBench
{
	using Rows = std::vector<std::string>;
	std::filesystem::path dir, project;
	std::string package, error;
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session{d, inputs};
	PianoRollViewModel roll{d, inputs, session};
	BranchesViewModel branches{d, inputs, session, roll};
	int64_t ran = 0; /* frames the machine ran, the seeks' too */

	HistoryBench(const std::string &pkg, const char *rom, const std::string &name) : package(pkg)
	{
		namespace fs = std::filesystem;
		dir = fs::temp_directory_path() / ("chimera-test-history-" + name + "-" +
			std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
		fs::create_directories(dir);
		fs::copy_file(rom, dir / "walker.testrom");
		project = dir / "walker.chimeraProject";
		session.turboSeek.set(true);
		session.cacheFolder.set((dir / "cache").string());
		session.backupFolder.set((dir / "backup").string());
		session.recoveryFolder.set((dir / "recovery").string());
		gameProject(package, (dir / "walker.testrom").string(), project);
	}
	~HistoryBench()
	{
		close();
		removeTree(dir);
	}
	void wait(double seconds) { d.until([] { return false; }, seconds); }
	std::filesystem::path cacheFolder() { return dir / "cache" / id; }
	std::filesystem::path history() { return cacheFolder() / "history.bin"; }
	std::string id;

	bool open(std::filesystem::path file = {})
	{
		if (file.empty()) file = project;
		const int64_t was = session.opens.get();
		session.run("openProject", {file.string(), package}, error);
		if (!d.until([&] { return session.opens.get() > was && session.isOpen.get() && session.hasProject.get(); }, 60)) return false;
		return opened();
	}
	/* the machine's own turn ends with its history read, and what that says comes after */
	bool opened()
	{
		id = session.projectId.get();
		session.onMachineWait([this](ce_session *s) {
			if (s != nullptr) ce_session_add_frame_watch(s, [](void *self, ce_session *) { static_cast<HistoryBench *>(self)->ran++; }, this);
		});
		wait(0.1);
		return session.isOpen.get();
	}
	bool reboot()
	{
		const int64_t was = session.opens.get();
		session.run("restart", {}, error);
		return d.until([&] { return session.opens.get() > was && session.isOpen.get(); }, 60) && opened();
	}
	bool close()
	{
		if (!session.isOpen.get()) return true;
		session.run("close", {}, error);
		return d.until([&] { return !session.isOpen.get(); }, 60);
	}
	bool save(const std::filesystem::path &as = {})
	{
		session.run("saveProject", {as.empty() ? std::string() : as.string()}, error);
		const bool ok = d.until([&] { return !session.unsaved.get() && (as.empty() || session.projectPath.get() == as.string()); }, 30);
		session.onMachineWait([](ce_session *) {});
		wait(0.05);
		id = session.projectId.get();
		return ok;
	}
	bool seek(int64_t to)
	{
		session.run("seek", {to}, error);
		const bool there = d.until([&] { return session.frame.get() == to; }, 60);
		session.onMachineWait([](ce_session *) {});
		return there;
	}
	/* how far the stored states go */
	int64_t newest()
	{
		int64_t n = -1;
		session.onMachineWait([&](ce_session *s) {
			if (s != nullptr) n = ce_session_greenzone_nearest(s, INT64_MAX);
		});
		return n;
	}
	/* what the project's file holds, changed with no Chimera in between: its id stays */
	void changeFile(const std::function<void(std::string &, Rows &)> &change, std::filesystem::path file = {})
	{
		if (file.empty()) file = project;
		const char *why = nullptr;
		ce_project *p = ce_project_open(file.string().c_str(), &why);
		CHECK(p != nullptr);
		if (p == nullptr) return;
		ce_project_resolve_dir(p, file.parent_path().string().c_str());
		uint64_t len = 0;
		const char *text = ce_project_log_text(p, &len);
		ce_movie_log *log = ce_movie_log_new();
		ce_movie_log_parse(log, text, len);
		std::string key = ce_movie_log_key(log) != nullptr ? ce_movie_log_key(log) : "";
		Rows rows;
		for (int64_t i = 0; i < ce_movie_log_count(log); i++) rows.push_back(ce_movie_log_entry(log, i));
		change(key, rows);
		ce_movie_log_clear(log);
		ce_movie_log_set_key(log, key.c_str());
		for (const std::string &row : rows) ce_movie_log_add(log, row.c_str());
		text = ce_movie_log_serialize(log, 0, &len);
		ce_project_set_log_text(p, text, len);
		CHECK(ce_project_save(p, file.string().c_str(), &why) == 0);
		ce_movie_log_free(log);
		ce_project_free(p);
	}
	std::string movie() { return inputs.text(); }
	/* the same as the input it gives: an edit may name a movie's columns or
	 * write a press by another letter, and the text is then another */
	std::string input()
	{
		std::string out;
		for (int64_t f = 0; f < inputs.size(); f++)
		{
			for (size_t k = 0; k < session.buttonNames().size(); k++) out += inputs.at(f).test(k) ? '1' : '0';
			out += '\n';
		}
		return out;
	}
	std::vector<uint8_t> ram() { return session.readDomain("RAM"); }
	/* the RAM after `frames` frames of a movie on a machine of another process
	 * (chimera-run), which has no greenzone and plays from frame 0; one
	 * process has room for one machine of this core */
	std::vector<uint8_t> played(const std::string &text, int64_t frames)
	{
		const auto known = playedBefore.find({text, frames});
		if (known != playedBefore.end()) return known->second;
		namespace fs = std::filesystem;
		const fs::path folder = dir / "fresh", file = folder / "fresh.chimeraProject", out = folder / "ram.bin";
		fs::create_directories(folder);
		fs::remove(out);
		const char *why = nullptr;
		ce_project *p = ce_project_open(project.string().c_str(), &why);
		CHECK(p != nullptr);
		if (p == nullptr) return {};
		ce_project_set_log_text(p, text.data(), text.size());
		CHECK(ce_project_save(p, file.string().c_str(), &why) == 0);
		ce_project_free(p);
		const char *runner = std::getenv("CHIMERA_RUN");
		Subprocess run;
		std::string failed;
		CHECK(runner != nullptr && run.start(runner, {"--project", file.string(), package, "--files", dir.string(), "--frames",
			std::to_string(frames), "--dump", "RAM=" + out.string()}, failed));
		run.closeInput();
		CHECK(run.wait(60000) == 0);
		const std::string bytes = readFile(out);
		CHECK(bytes.size() == 4096);
		return playedBefore[{text, frames}] = std::vector<uint8_t>(bytes.begin(), bytes.end());
	}
	std::map<std::pair<std::string, int64_t>, std::vector<uint8_t>> playedBefore;
	/* the machine put on a state stored for that frame itself, with nothing run */
	bool loadedAsPlayed(int64_t frame)
	{
		bool there = false;
		std::vector<uint8_t> got;
		session.onMachineWait([&](ce_session *s) {
			there = s != nullptr && ce_session_seek(s, frame) == 0;
		});
		return there && ram() == played(movie(), frame);
	}
	/* where the person goes: to a frame, from frame 0 */
	bool goneAsPlayed(int64_t frame)
	{
		if (!seek(0) || !seek(frame)) return false;
		return ram() == played(movie(), frame);
	}
};

/* A project's stored greenzone is used only when it was made from the movie
 * the project has (user-decided, 2026-12-01): another one's, or one that does
 * not say, is dropped whole, once, and said; the same movie's is kept,
 * whatever else changed, and its states are the ones restored. */
bool historyOfItsMovie(const char *package, const char *rom, const char *slotsPackage)
{
	namespace fs = std::filesystem;
	using Rows = HistoryBench::Rows;
	constexpr int64_t N = 40;
	const std::string down = "|.D......|", up = "|U.......|", none = "|........|";
	const std::string otherMovie = "The stored greenzone was dropped: it was made from a different movie.";
	const std::string noMovie = "The stored greenzone was dropped: an older version of Chimera made it";
	std::string error;
	if (std::getenv("CHIMERA_RUN") == nullptr)
	{
		std::printf("SKIP the movie a greenzone was made from: no runner (CHIMERA_RUN) to check the machine against\n");
		return false;
	}
	/* forty rows that each move the cursor */
	auto fill = [&](HistoryBench &b) {
		b.changeFile([&](std::string &, Rows &rows) {
			rows.clear();
			for (int64_t i = 0; i < N; i++) rows.push_back(i % 2 == 0 ? down : up);
		});
	};
	auto play = [&](HistoryBench &b) {
		fill(b);
		return b.open() && b.seek(N) && b.save();
	};
	auto says = [](HistoryBench &b, const std::string &text) { return b.session.status.get().rfind(text, 0) == 0; };
	auto quiet = [&](HistoryBench &b) { return b.session.status.get().find("stored greenzone was dropped") == std::string::npos; };
	auto flip = [&](HistoryBench &b, int64_t row) {
		const uint64_t was = b.inputs.at(row).test(0) ? 1 : 0;
		b.roll.run("toggle", {row, int64_t{0}}, error);
		return (b.inputs.at(row).test(0) ? 1u : 0u) != was && b.d.until([&] { return b.session.unsaved.get(); }, 10);
	};
	/* opened: dropped, said, and not there to be dropped again */
	auto dropped = [&](HistoryBench &b, const std::string &why) {
		return b.newest() == 0 && says(b, why) && !fs::exists(b.history()) && b.session.greenEnd.get() == 0;
	};
	/* opened: kept and not a word. The end is reached from the state before
	 * it: one frame is run, and the RAM is the movie's */
	auto keptAndUsed = [&](HistoryBench &b, int64_t end) {
		if (!quiet(b) || b.newest() != end || b.session.greenEnd.get() != end) return false;
		b.ran = 0;
		if (!b.seek(end) || b.ran != 1) return false;
		return b.ram() == b.played(b.movie(), end) && b.loadedAsPlayed(end);
	};
	auto again = [&](HistoryBench &b) { return b.close() && fs::exists(b.history()) && b.open(); };
	auto idIn = [](const fs::path &file) {
		const std::string bytes = readFile(file);
		uint64_t len = 0;
		for (int i = 0; i < 8 && bytes.size() >= 23; i++) len |= static_cast<uint64_t>(static_cast<uint8_t>(bytes[15 + static_cast<size_t>(i)])) << (8 * i);
		return bytes.size() >= 23 + len ? bytes.substr(23, static_cast<size_t>(len)) : std::string();
	};
	/* the same file under another id, as another build would have written it */
	auto withId = [&](const std::string &bytes, const std::string &id, const std::string &magic = "ChimeraHistory5") {
		uint64_t was = 0;
		for (int i = 0; i < 8; i++) was |= static_cast<uint64_t>(static_cast<uint8_t>(bytes[15 + static_cast<size_t>(i)])) << (8 * i);
		std::string out = magic;
		for (int i = 0; i < 8; i++) out += static_cast<char>(static_cast<uint64_t>(id.size()) >> (8 * i));
		return out + id + bytes.substr(23 + static_cast<size_t>(was));
	};
	auto put = [](const fs::path &file, const std::string &bytes) { std::ofstream(file, std::ios::binary | std::ios::trunc) << bytes; };

	/* the file changed outside Chimera, its id and its cache kept: read only,
	 * on a state stored for the end itself, and recording past it */
	const std::vector<std::pair<const char *, std::function<void(std::string &, Rows &)>>> changes = {
		{"first row", [&](std::string &, Rows &r) { r[0] = none; }},
		{"middle row", [&](std::string &, Rows &r) { r[20] = none; }},
		{"last row", [&](std::string &, Rows &r) { r.back() = none; }},
		{"two rows swapped", [&](std::string &, Rows &r) { std::swap(r[19], r[20]); }},
		{"a row added first", [&](std::string &, Rows &r) { r.insert(r.begin(), none); }},
		{"a row added last", [&](std::string &, Rows &r) { r.push_back(down); }},
		{"the first row taken out", [&](std::string &, Rows &r) { r.erase(r.begin()); }},
		{"the last row taken out", [&](std::string &, Rows &r) { r.pop_back(); }},
		/* the same lines, read by other columns */
		{"the columns in another order", [&](std::string &k, Rows &) { k = "#P1 Left|P1 Right|P1 Up|P1 Down|P1 A|P1 B|P1 Select|P1 Start|"; }},
	};
	for (const auto &[name, change] : changes)
	{
		const int was = failures;
		HistoryBench b(package, rom, "changed");
		CHECK(play(b) && b.close() && fs::exists(b.history()));
		b.changeFile(change);
		CHECK(b.open());
		const int64_t end = b.inputs.size();
		CHECK(dropped(b, otherMovie));
		CHECK(b.loadedAsPlayed(end));
		CHECK(b.seek(0));
		b.session.recordingMode.set(true);
		CHECK(b.goneAsPlayed(end + 3));
		b.session.recordingMode.set(false);
		/* what is stored in its place is the new movie's, and is kept */
		CHECK(b.save() && again(b) && keptAndUsed(b, end + 3));
		if (failures != was) std::fprintf(stderr, "  (changed outside: %s)\n", name);
	}

	/* the same movie: its states are kept and used after each */
	{
		HistoryBench b(package, rom, "same");
		CHECK(play(b) && again(b) && keptAndUsed(b, N));
		/* The hash itself, worked out from the rows apart from Chimera's code:
		 * every system and processor saves this one, so a project moved
		 * between them keeps its greenzone */
		CHECK(b.close());
		const std::string id = idIn(b.history());
		CHECK_TEXT(id.substr(id.size() - std::min<size_t>(id.size(), 47)), "#movie=920609CAE09723DDE3A509F74B4B6FB3CB4DB89B");
		CHECK(b.open() && keptAndUsed(b, N));
		/* markers and columns are not the movie */
		CHECK(b.roll.run("addMarker", {int64_t{7}, std::string("here")}, error).has_value());
		CHECK(b.save() && again(b) && b.roll.markerCount.get() == 1 && keptAndUsed(b, N));
		CHECK(b.roll.run("hideColumn", {std::string("P1 B")}, error).has_value());
		CHECK(b.save() && again(b) && keptAndUsed(b, N));
		/* a backup, the autosave, and an autosave that is a backup */
		CHECK(b.session.run("saveBackup", {}, error).has_value());
		CHECK(b.d.until([&] { return fs::exists(b.dir / "backup") && !fs::is_empty(b.dir / "backup"); }, 20));
		CHECK(again(b) && keptAndUsed(b, N));
		CHECK(flip(b, 30) && b.seek(N));
		b.session.autosaveSeconds.set(1);
		CHECK(b.d.until([&] { return !b.session.unsaved.get(); }, 20));
		b.session.autosaveSeconds.set(0);
		CHECK(again(b) && b.inputs.at(30).test(0) && keptAndUsed(b, N));
		/* an edit made and saved here, and one taken back: to what the file holds */
		CHECK(flip(b, 20) && b.seek(N) && b.save() && again(b) && keptAndUsed(b, N));
		const std::string before = b.input();
		CHECK(flip(b, 10) && b.roll.run("undo", {}, error).has_value() && b.input() == before && b.seek(N));
		CHECK(b.save() && again(b) && keptAndUsed(b, N));
		/* taken back and not played since: the states before the edit */
		CHECK(b.seek(0) && flip(b, 25) && b.roll.run("undo", {}, error).has_value() && b.input() == before);
		CHECK(again(b) && quiet(b) && b.newest() == 25 && b.goneAsPlayed(N));
		/* started again, nothing saved; then with an edit, which is saved */
		CHECK(b.reboot() && b.seek(N) && again(b) && keptAndUsed(b, N));
		CHECK(flip(b, 15) && b.reboot() && b.seek(N) && b.save() && again(b) && keptAndUsed(b, N));
		/* a project of its own: its greenzone, and the first's still its own */
		const fs::path first = b.project, firstHistory = b.history(), second = b.dir / "second.chimeraProject";
		CHECK(b.save(second) && b.history() != firstHistory && b.close() && fs::exists(b.history()));
		CHECK(b.open(second) && keptAndUsed(b, N));
		CHECK(b.close() && b.open(first) && keptAndUsed(b, N));
	}

	{
		HistoryBench b(package, rom, "written");
		CHECK(play(b) && b.close());
		/* the same input as another program may write it: the columns in
		 * another order and their lines with them, other letters, and a column
		 * for a control this machine does not have */
		b.changeFile([&](std::string &k, Rows &rows) {
			k = "#P1 Down|P1 Up|P1 Left|P1 Right|P1 A|P1 B|P1 Select|P1 Start|P9 None|";
			for (std::string &r : rows) r = r[1] != '.' ? "|.x.......|" : "|y........|";
		});
		CHECK(b.open() && keptAndUsed(b, N));
		/* and saved here, with those columns */
		CHECK(b.save() && again(b) && keptAndUsed(b, N));
	}

	/* within Chimera: rows ahead of the machine, which has not moved since the
	 * edit, so its states are still the old movie's when the project closes */
	for (int64_t row : {int64_t{0}, int64_t{20}, N - 1})
	{
		HistoryBench b(package, rom, "ahead");
		CHECK(play(b) && b.seek(0) && flip(b, row) && b.save() && again(b));
		CHECK(quiet(b) && b.newest() == row && b.loadedAsPlayed(N) && b.goneAsPlayed(N));
	}
	/* closed with changes not saved: the states both movies made are kept,
	 * as those of the one in the file */
	{
		HistoryBench b(package, rom, "unsaved");
		CHECK(play(b));
		const std::string saved = b.input();
		/* played with the edit */
		CHECK(flip(b, 20) && b.seek(N) && again(b));
		CHECK(b.input() == saved && quiet(b) && b.newest() == 20 && b.loadedAsPlayed(N) && b.goneAsPlayed(N));
		/* edited ahead of the machine */
		CHECK(b.seek(0) && flip(b, 12) && again(b));
		CHECK(b.input() == saved && quiet(b) && b.newest() == 12 && b.loadedAsPlayed(N) && b.goneAsPlayed(N));
		/* played with an edit, then put back ahead of the machine: what the
		 * file holds, and the states are not */
		CHECK(flip(b, 20) && b.seek(N) && b.seek(0) && flip(b, 20) && b.input() == saved && again(b));
		CHECK(b.input() == saved && quiet(b) && b.newest() == 20 && b.loadedAsPlayed(N) && b.goneAsPlayed(N));
		/* rows recorded past the end, and an edit started again with */
		b.session.recordingMode.set(true);
		CHECK(b.seek(N + 5) && again(b) && b.input() == saved && keptAndUsed(b, N));
		CHECK(flip(b, 18) && b.reboot() && b.seek(N) && again(b));
		CHECK(b.input() == saved && quiet(b) && b.newest() == 18 && b.goneAsPlayed(N));
		/* another project opened over it, which closes it too */
		CHECK(flip(b, 14) && b.seek(N) && b.open());
		CHECK(b.input() == saved && quiet(b) && b.newest() == 14 && b.goneAsPlayed(N));
	}
	/* an older greenzone left under a newer movie, as a close that cannot
	 * write one leaves it */
	{
		HistoryBench b(package, rom, "left");
		CHECK(play(b) && b.close());
		const std::string old = readFile(b.history());
		CHECK(b.open() && flip(b, 20) && b.seek(N) && b.save() && b.close());
		put(b.history(), old);
		CHECK(b.open() && dropped(b, otherMovie) && b.goneAsPlayed(N));
	}
	/* after a crash: a session that did not end keeps none, with nothing to
	 * say; and its work recovered, then closed without being saved, leaves
	 * none of its states to the file's movie */
	{
		HistoryBench b(package, rom, "crash");
		CHECK(play(b));
		const std::string saved = b.input();
		CHECK(flip(b, 20) && b.seek(N));
		const std::string unsaved = b.input();
		const fs::path kept = b.dir / "recovery" / b.id, aside = b.dir / "aside";
		CHECK(b.d.until([&] { return fs::exists(kept / "snapshot.chimeraProject") && fs::exists(kept / "session.json") && fs::exists(kept / "work.journal"); }, 20));
		copyAsCrashed(kept, aside);
		CHECK(b.close() && fs::exists(b.history()));
		put(b.cacheFolder() / "session.running", "a session that never ended");
		fs::remove_all(kept);
		CHECK(b.open() && quiet(b) && b.newest() == 0 && b.input() == saved && b.goneAsPlayed(N) && b.close());
		std::string record = readFile(aside / "session.json");
		const std::string mine = "\"processId\": " + std::to_string(currentProcessId());
		const size_t at = record.find(mine);
		CHECK(at != std::string::npos);
		if (at != std::string::npos) put(aside / "session.json", record.replace(at, mine.size(), "\"processId\": 999999999"));
		fs::remove(b.history());
		fs::remove_all(kept);
		copyAsCrashed(aside, kept);
		b.session.run("openProject", {b.project.string(), b.package}, error);
		CHECK(b.d.until([&] { return !b.session.recoveredCopy.get().empty(); }, 30));
		const int64_t was = b.session.opens.get();
		CHECK(b.session.run("recoverWork", {true}, error).has_value());
		CHECK(b.d.until([&] { return b.session.opens.get() > was && b.session.isOpen.get(); }, 30) && b.opened());
		CHECK(b.input() == unsaved && b.session.unsaved.get() && b.seek(N));
		CHECK(again(b) && b.input() == saved);
		CHECK(dropped(b, otherMovie) && b.loadedAsPlayed(N) && b.goneAsPlayed(N));
	}

	/* saved while the movie is edited, as the engine does it in the
	 * background: the file is of the movie as it was when the save was asked
	 * for, and its states are that movie's */
	{
		HistoryBench b(package, rom, "background");
		CHECK(play(b));
		const std::string before = b.movie();
		const fs::path file = b.dir / "background.bin";
		const std::string name = file.string();
		auto parsed = [](const std::string &text) {
			ce_movie_log *log = ce_movie_log_new();
			ce_movie_log_parse(log, text.data(), text.size());
			return log;
		};
		auto edit = [&](ce_session *s, int64_t row) {
			std::vector<uint8_t> now(static_cast<size_t>(ce_session_button_count(s)));
			ce_session_movie_get(s, row, now.data(), nullptr);
			for (uint8_t &v : now) v = 0;
			return ce_session_movie_set(s, row, now.data(), nullptr) == 0;
		};
		std::string after;
		b.session.onMachineWait([&](ce_session *s) {
			CHECK(ce_session_history_save_later(s, name.c_str(), "bench", nullptr) == 0);
			CHECK(edit(s, 5)); /* while it is written */
			CHECK(ce_session_history_save_wait(s) == 0);
			/* not the movie's now; the one it was asked for's, of which the rows before the edit are still this one's */
			CHECK(ce_session_history_load(s, name.c_str(), "bench", nullptr) == CE_HISTORY_OTHER_MOVIE);
			ce_movie_log *old = parsed(before);
			CHECK(ce_session_history_load(s, name.c_str(), "bench", old) == 0);
			CHECK(ce_session_greenzone_nearest(s, INT64_MAX) == 5);
			ce_movie_log_free(old);
			/* an edit no move has honoured yet, then a save: the new movie's, and no state of the old one past it */
			CHECK(ce_session_seek(s, N) == 0 && edit(s, 3));
			CHECK(ce_session_history_save_later(s, name.c_str(), "bench", nullptr) == 0 && ce_session_history_save_wait(s) == 0);
			CHECK(ce_session_history_load(s, name.c_str(), "bench", nullptr) == 0);
			CHECK(ce_session_greenzone_nearest(s, INT64_MAX) == 3);
			CHECK(ce_session_seek(s, N) == 0);
		});
		CHECK(b.ram() == b.played(b.movie(), N));
		/* edits that come from another thread at any moment of the save */
		int mixed = 0, unread = 0, whole = 0;
		b.session.onMachineWait([&](ce_session *s) {
			const std::vector<uint8_t> press = [&] {
				std::vector<uint8_t> v(static_cast<size_t>(ce_session_button_count(s)));
				v[0] = 1;
				return v;
			}();
			const std::vector<uint8_t> blank(press.size());
			/* the machine after all rows, with row 10 blank and pressed */
			std::string text[2];
			std::vector<uint8_t> end[2];
			for (int v = 0; v < 2; v++)
			{
				ce_session_movie_set(s, 10, v != 0 ? press.data() : blank.data(), nullptr);
				uint64_t len = 0;
				const char *t = ce_session_movie_text(s, &len);
				text[v] = std::string(t, static_cast<size_t>(len));
				end[v] = b.played(text[v], N);
			}
			CHECK(end[0] != end[1]);
			ce_movie_log *of[2] = {parsed(text[0]), parsed(text[1])};
			for (int round = 0; round < 400; round++)
			{
				const int now = round & 1;
				ce_session_movie_set(s, 10, now != 0 ? press.data() : blank.data(), nullptr);
				CHECK(ce_session_seek(s, N) == 0);
				std::atomic<bool> ready{false}, go{false};
				std::thread editor([&] {
					ready = true;
					while (!go) {}
					const auto until = std::chrono::steady_clock::now() + std::chrono::nanoseconds(round % 100 * 500);
					while (std::chrono::steady_clock::now() < until) {}
					ce_session_movie_set(s, 10, now != 0 ? blank.data() : press.data(), nullptr);
				});
				while (!ready) {}
				go = true;
				CHECK(ce_session_history_save_later(s, name.c_str(), "bench", nullptr) == 0);
				editor.join();
				CHECK(ce_session_history_save_wait(s) == 0);
				/* whichever movie the file says it is of, the states it holds are that one's */
				int took = -1;
				for (int v = 0; v < 2 && took < 0; v++)
				{
					CHECK(ce_session_movie_load(s, of[v]) == 0);
					if (ce_session_history_load(s, name.c_str(), "bench", nullptr) == 0) took = v;
				}
				if (took < 0) { unread++; continue; }
				/* a save that heard of the edit has no state past it */
				if (ce_session_greenzone_nearest(s, INT64_MAX) != N) continue;
				whole++;
				CHECK(ce_session_greenzone_restore(s, N) == 0);
				std::vector<uint8_t> got(end[0].size());
				for (int32_t i = 0; i < ce_session_domain_count(s); i++)
					if (std::string(ce_session_domain_name(s, i)) == "RAM") ce_session_domain_read(s, i, 0, got.data(), static_cast<int64_t>(got.size()));
				if (got != end[took]) mixed++;
			}
			ce_movie_log_free(of[0]);
			ce_movie_log_free(of[1]);
		});
		CHECK(mixed == 0 && unread == 0 && whole > 20);
		std::printf("a greenzone saved while the movie was edited: %d of 400 saves kept the state after the edit\n", whole);
	}

	/* one from an older Chimera, which says no movie: dropped once, and the
	 * one stored in its place is kept with nothing said */
	{
		HistoryBench b(package, rom, "older");
		CHECK(play(b) && b.close());
		const std::string now = readFile(b.history()), id = idIn(b.history());
		const size_t mark = id.find("#movie=");
		const size_t format = id.find("#f");
		CHECK(mark != std::string::npos && format != std::string::npos && format < mark);
		const std::string machine = id.substr(0, mark), noFormat = id.substr(0, format);
		const std::vector<std::pair<const char *, std::string>> older = {
			{"this machine's", withId(now, machine)},
			{"an older readable format", withId(now, noFormat + "#f1")},
			{"from before formats", withId(now, noFormat)},
			{"another machine's", withId(now, "another" + machine)},
			{"the uncompressed layout", withId(now, machine, "ChimeraHistory3")},
			{"a version no longer read", withId(now, machine, "ChimeraHistory2")},
		};
		for (const auto &[name, bytes] : older)
		{
			const int was = failures;
			put(b.history(), bytes);
			CHECK(b.open() && dropped(b, noMovie) && b.seek(N));
			CHECK(b.loadedAsPlayed(N) && again(b) && keptAndUsed(b, N) && b.close());
			if (failures != was) std::fprintf(stderr, "  (older: %s)\n", name);
		}
		/* an older format that is still read, with its movie said, is kept */
		put(b.history(), withId(now, noFormat + "#f1" + id.substr(mark)));
		CHECK(b.open() && keptAndUsed(b, N) && b.close());
		/* another machine's, its movie said: not loaded, and not a word, as before */
		put(b.history(), withId(now, "another" + id));
		CHECK(b.open() && quiet(b) && b.newest() == 0 && b.goneAsPlayed(N) && b.close());
		/* cut short, empty, damaged: none of it is used, and the project plays */
		const size_t states = 23 + id.size();
		const std::string hash = id.substr(mark + 7);
		std::string flipped = hash, lower = hash;
		flipped[39] = flipped[39] == '0' ? '1' : '0';
		lower[0] = 'g';
		for (size_t length : {size_t{0}, size_t{5}, size_t{15}, size_t{20}, size_t{23}, size_t{30}, states - 20, states - 1, states, states + 12, now.size() / 2, now.size() - 1})
		{
			const int was = failures;
			put(b.history(), now.substr(0, length));
			CHECK(b.open() && b.newest() == 0 && b.session.greenEnd.get() == 0 && b.goneAsPlayed(N) && b.close());
			if (failures != was) std::fprintf(stderr, "  (cut to %zu)\n", length);
		}
		for (const std::string &bad : {hash.substr(0, 39), hash + "0", std::string(), lower})
		{
			put(b.history(), withId(now, id.substr(0, mark + 7) + bad));
			CHECK(b.open() && b.newest() == 0 && b.session.greenEnd.get() == 0 && b.goneAsPlayed(N) && b.close());
		}
		put(b.history(), withId(now, id.substr(0, mark + 7) + flipped));
		CHECK(b.open() && dropped(b, otherMovie) && b.goneAsPlayed(N) && b.close());
		/* decided before the states are read: another movie's is said to be
		 * that though the rest of the file is gone */
		put(b.history(), withId(now, id.substr(0, mark + 7) + flipped).substr(0, states));
		CHECK(b.open() && dropped(b, otherMovie) && b.close());
	}

	/* branches and markers are not in it: there, and working, after it goes */
	{
		HistoryBench b(package, rom, "branches");
		CHECK(play(b));
		CHECK(b.roll.run("addMarker", {int64_t{7}, std::string("here")}, error).has_value());
		CHECK(b.branches.run("create", {std::string("kept")}, error).has_value());
		CHECK(b.d.until([&] { return b.branches.made.get() == 1; }, 20));
		const std::string branch = b.movie();
		CHECK(b.save() && b.close());
		b.changeFile([&](std::string &, Rows &r) { r[3] = none; });
		CHECK(b.open() && dropped(b, otherMovie));
		CHECK(b.branches.count.get() == 1 && b.roll.markerCount.get() == 1);
		/* the marker's state is stored again as the movie plays */
		CHECK(b.seek(N) && b.ram() == b.played(b.movie(), N));
		bool stored = false;
		b.session.onMachineWait([&](ce_session *s) { stored = ce_session_greenzone_nearest(s, 7) == 7; });
		CHECK(stored && b.loadedAsPlayed(7));
		/* the branch is its own movie, loaded from its own state */
		const int64_t was = b.branches.loads.get();
		b.ran = 0;
		CHECK(b.branches.run("load", {int64_t{0}}, error).has_value());
		CHECK(b.d.until([&] { return b.branches.loads.get() > was && b.session.frame.get() == N; }, 30));
		b.session.onMachineWait([](ce_session *) {});
		CHECK(b.ran == 0 && b.movie() == branch && b.ram() == b.played(branch, N) && b.goneAsPlayed(N));
	}

	/* an analog value, with every button the same */
	std::error_code ec;
	if (slotsPackage != nullptr && fs::file_size(slotsPackage, ec) != 0 && !ec)
	{
		HistoryBench b(slotsPackage, rom, "axes");
		CHECK(b.open() && b.session.axes().size() == 1);
		b.session.recordingMode.set(true);
		CHECK(b.seek(N) && b.save() && again(b) && b.newest() == N && quiet(b) && b.close());
		bool changed = false;
		b.changeFile([&](std::string &, Rows &rows) {
			const size_t at = rows[20].find("    0,");
			changed = at != std::string::npos;
			if (changed) rows[20].replace(at, 6, "   -7,");
		});
		CHECK(changed && b.open() && dropped(b, otherMovie));
		CHECK(b.seek(N) && again(b) && b.newest() == N && quiet(b));
		/* a value written with other spaces is the same value */
		CHECK(b.close());
		b.changeFile([&](std::string &, Rows &rows) {
			const size_t at = rows[20].find("   -7,");
			changed = at != std::string::npos;
			if (changed) rows[20].replace(at, 6, "-7,");
		});
		CHECK(changed && b.open() && b.newest() == N && quiet(b));
	}
	else
		std::printf("SKIP a greenzone and an analog value: no slots package given\n");
	return true;
}

/* forty rows that each move the cursor, played to the end and saved; with
 * lastStill, the last row moves nothing, so the end differs with columns
 * read in another order */
static bool playedForty(HistoryBench &b, bool lastStill = false)
{
	b.changeFile([&](std::string &, HistoryBench::Rows &rows) {
		rows.clear();
		for (int i = 0; i < 40; i++) rows.push_back(lastStill && i == 39 ? "|........|" : i % 2 == 0 ? "|.D......|" : "|U.......|");
	});
	return b.open() && b.seek(40) && b.save();
}

/* Up flipped on a row, by the piano roll, as a person's edit */
static bool flipUp(HistoryBench &b, int64_t row)
{
	std::string error;
	const bool was = b.inputs.at(row).test(0);
	b.roll.run("toggle", {row, int64_t{0}}, error);
	return b.inputs.at(row).test(0) != was;
}

/* A branch made in the moment before the machine is told of an edit: its
 * movie has the edit, and its state is the machine that movie makes - the
 * machine plays the edit before the state is taken (user-decided,
 * 2026-12-02) */
bool branchOfOneMoment(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	if (std::getenv("CHIMERA_RUN") == nullptr)
	{
		std::printf("SKIP a branch made as an edit comes: no runner (CHIMERA_RUN) to check the machine against\n");
		return false;
	}
	std::string error;
	/* the machine kept busy while what is given is asked of it, so that it
	 * comes to all of it later, in that order */
	auto whileBusy = [](HistoryBench &b, const std::function<void()> &asked) {
		std::atomic<bool> go{false};
		b.session.onMachine([&go](ce_session *) {
			while (!go) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		});
		asked();
		go = true;
		b.session.onMachineWait([](ce_session *) {});
	};
	auto made = [](HistoryBench &b, int64_t n) { return b.d.until([&] { return b.branches.made.get() == n; }, 30); };
	/* loaded from its state, with nothing played, onto the machine its movie makes */
	auto fromItsState = [](HistoryBench &b, int64_t index, int64_t frame) {
		std::string why;
		if (!b.seek(0)) return false;
		b.ran = 0;
		const int64_t was = b.branches.loads.get();
		b.branches.run("load", {index}, why);
		/* the frame is waited for too: the machine sends it just after the
		 * load's answer, and the test can read the answer before it comes */
		if (!b.d.until([&] { return b.branches.loads.get() > was && b.session.frame.get() == frame; }, 30)) return false;
		b.session.onMachineWait([](ce_session *) {});
		return b.ran == 0 && b.ram() == b.played(b.movie(), frame);
	};
	/* asked for before the edit's turn */
	{
		HistoryBench b(package, rom, "branch-edit");
		CHECK(playedForty(b));
		whileBusy(b, [&] {
			CHECK(b.branches.run("create", {std::string("one")}, error).has_value());
			CHECK(flipUp(b, 20));
		});
		CHECK(made(b, 1) && b.inputs.at(20).test(0));
		CHECK(fromItsState(b, 0, 40));
		/* and from the project opened again */
		CHECK(b.save() && b.close() && b.open());
		CHECK(b.branches.count.get() == 1 && fromItsState(b, 0, 40) && b.inputs.at(20).test(0));
	}
	/* between two edits, each before the machine; and an edit ahead of it, which is not played */
	{
		HistoryBench b(package, rom, "branch-edits");
		CHECK(playedForty(b));
		whileBusy(b, [&] {
			CHECK(flipUp(b, 30));
			CHECK(b.branches.run("create", {std::string("two")}, error).has_value());
			CHECK(flipUp(b, 10));
		});
		CHECK(made(b, 1));
		CHECK(fromItsState(b, 0, 40) && b.inputs.at(30).test(0) && b.inputs.at(10).test(0));
		CHECK(b.seek(10));
		whileBusy(b, [&] {
			CHECK(flipUp(b, 30));
			b.ran = 0;
			CHECK(b.branches.run("create", {std::string("ahead")}, error).has_value());
		});
		CHECK(made(b, 2) && b.ran == 0 && !b.inputs.at(30).test(0));
		CHECK(fromItsState(b, 1, 10));
	}
	/* the engine's answer, asked directly: a movie loaded that parts from the
	 * machine's before its frame leaves the machine past an edit, which
	 * waits too; one that parts at or after it does not */
	{
		HistoryBench b(package, rom, "branch-waiting");
		CHECK(playedForty(b));
		bool past = false;
		b.session.onMachineWait([&](ce_session *s) {
			uint64_t len = 0;
			const char *text = ce_session_movie_text(s, &len);
			ce_movie_log *log = ce_movie_log_new();
			ce_movie_log_parse(log, text, len);
			ce_movie_log_set(log, 30, "|........|");
			ce_session_movie_load(s, log);
			ce_movie_log_free(log);
			past = ce_session_edits_waiting(s, 40) == 1 && ce_session_edits_waiting(s, 30) == 0;
			ce_session_seek(s, 40);
			past = past && ce_session_edits_waiting(s, 40) == 0;
		});
		CHECK(past);
	}
	/* an edit made while the machine plays the ones before it: early, on a
	 * frame of its way back (the engine's), and late, on the frame it shows
	 * (the window's) */
	for (const bool early : {true, false})
	{
		HistoryBench b(package, rom, early ? "branch-during" : "branch-after");
		CHECK(playedForty(b));
		struct During
		{
			std::atomic<bool> armed{false};
			bool done = false;
		} during;
		auto editRow25 = [&during](ce_session *s) {
			if (!during.armed || during.done || ce_session_frame(s) >= 25) return;
			during.done = true;
			std::vector<uint8_t> row(static_cast<size_t>(ce_session_button_count(s)));
			ce_session_movie_get(s, 25, row.data(), nullptr);
			row[0] = row[0] != 0 ? 0 : 1;
			ce_session_movie_set(s, 25, row.data(), nullptr);
		};
		static std::function<void(ce_session *)> watched;
		watched = editRow25;
		const ce_frame_fn watch = [](void *, ce_session *s) { watched(s); };
		int hooks = -1;
		if (early) b.session.onMachineWait([&](ce_session *s) { ce_session_add_frame_watch(s, watch, nullptr); });
		else hooks = b.session.addMachineHooks([&during](ce_session *s) {
			if (during.armed && !during.done)
			{
				during.done = true;
				std::vector<uint8_t> row(static_cast<size_t>(ce_session_button_count(s)));
				ce_session_movie_get(s, 25, row.data(), nullptr);
				row[0] = row[0] != 0 ? 0 : 1;
				ce_session_movie_set(s, 25, row.data(), nullptr);
			}
		}, {});
		/* the branch's turn first: the way back is its own */
		whileBusy(b, [&] {
			CHECK(b.branches.run("create", {std::string("three")}, error).has_value());
			CHECK(flipUp(b, 5));
			during.armed = true;
		});
		CHECK(made(b, 1) && during.done);
		during.armed = false;
		if (early) b.session.onMachineWait([&](ce_session *s) { ce_session_remove_frame_watch(s, watch, nullptr); });
		else b.session.removeMachineHooks(hooks);
		CHECK(!b.inputs.at(5).test(0) && !b.inputs.at(25).test(0) && fromItsState(b, 0, 40));
		if (failures != 0) std::fprintf(stderr, "  (an edit %s)\n", early ? "on the way back" : "on the frame shown");
	}
	return true;
}

/* With the greenzone off, a branch's state stands in for the frame it was
 * made on, when the movie gives the same input up to there: by its input,
 * not by its text (user-decided, 2026-12-02) */
bool branchStateByInput(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	if (std::getenv("CHIMERA_RUN") == nullptr)
	{
		std::printf("SKIP a branch's state with the greenzone off: no runner (CHIMERA_RUN) to check the machine against\n");
		return false;
	}
	std::string error;
	const std::vector<std::pair<const char *, std::function<void(std::string &, HistoryBench::Rows &)>>> changes = {
		{"nothing", [](std::string &, HistoryBench::Rows &) {}},
		{"the columns in another order, the lines as they were",
			[](std::string &k, HistoryBench::Rows &) { k = "#P1 Left|P1 Right|P1 Up|P1 Down|P1 A|P1 B|P1 Select|P1 Start|"; }},
		{"the columns in another order and the lines with them",
			[](std::string &k, HistoryBench::Rows &rows) {
				k = "#P1 Down|P1 Up|P1 Left|P1 Right|P1 A|P1 B|P1 Select|P1 Start|";
				for (std::string &r : rows) r = r[1] == 'U' ? "|.x......|" : r[2] == 'D' ? "|D.......|" : r;
			}},
		{"the presses written with other letters, the columns as they were",
			[](std::string &, HistoryBench::Rows &rows) {
				for (std::string &r : rows) r = r[1] == 'U' ? "|y.......|" : r[2] == 'D' ? "|.x......|" : r;
			}},
		{"one row", [](std::string &, HistoryBench::Rows &rows) { rows[20] = "|........|"; }},
	};
	for (const auto &[name, change] : changes)
	{
		const int was = failures;
		HistoryBench b(package, rom, "branch-input");
		CHECK(playedForty(b, true));
		CHECK(b.branches.run("create", {std::string("end")}, error).has_value());
		CHECK(b.d.until([&] { return b.branches.made.get() == 1; }, 30));
		b.session.greenzonePeriod.set(0);
		b.session.unsaved.set(true);
		CHECK(b.save() && b.close());
		/* the branch's state alone: no greenzone kept */
		fs::remove(b.history());
		b.changeFile(change);
		CHECK(b.open() && b.session.greenzonePeriod.get() == 0);
		/* the branches' states offered again, as a change of the greenzone does */
		b.session.greenzonePeriod.set(1);
		b.session.greenzonePeriod.set(0);
		b.session.onMachineWait([](ce_session *) {});
		const bool same = std::string(name) == "nothing" || std::string(name).find("and the lines") != std::string::npos ||
			std::string(name).find("other letters") != std::string::npos;
		b.ran = 0;
		bool sought = false;
		b.session.onMachineWait([&](ce_session *s) { sought = ce_session_seek(s, 40) == 0; });
		CHECK(sought && b.ram() == b.played(b.movie(), 40));
		CHECK(same ? b.ran == 0 : b.ran == 40);
		if (failures != was) std::fprintf(stderr, "  (changed: %s; %lld frames run)\n", name, static_cast<long long>(b.ran));
	}
	return true;
}

/* What the movie does not hold - an address frozen, memory, a bus, a
 * property or a register written, a state a script loaded - changes the
 * machine, and the states from the frame it first did are not saved with the
 * project; those before are, and are used (user-decided, 2026-12-02). Within
 * the session they stay as they were. */
bool historyKeepsNoChangedMachine(const char *package, const char *rom)
{
	namespace fs = std::filesystem;
	if (std::getenv("CHIMERA_RUN") == nullptr)
	{
		std::printf("SKIP a history after the machine was changed: no runner (CHIMERA_RUN) to check the machine against\n");
		return false;
	}
	std::string error;
	auto onRam = [](ce_session *s, const char *name) {
		for (int32_t i = 0; i < ce_session_domain_count(s); i++)
			if (std::string(ce_session_domain_name(s, i)) == name) return i;
		return -1;
	};
	auto property = [](ce_session *s, const char *name, const char *text) {
		uint32_t element = 0;
		const int32_t index = ce_session_property_find(s, name, &element);
		return index >= 0 && ce_session_property_set_text(s, index, element, text) == 0;
	};
	struct Change
	{
		const char *name;
		int64_t at;      /* the frame it is made on */
		int64_t kept;    /* the newest state the project keeps */
		std::function<bool(HistoryBench &)> make;
	};
	const std::vector<Change> changes = {
		{"nothing", 20, 40, [](HistoryBench &) { return true; }},
		/* written first by the step to the last frame: the frames before it are put back, not played */
		{"an address frozen", 20, 38, [&](HistoryBench &b) {
			return b.session.run("freeze", {std::string("RAM"), int64_t{0x800}, int64_t{1}, false, int64_t{0x5A}}, error).has_value(); }},
		{"an address frozen, then played again from before", 30, 8, [&](HistoryBench &b) {
			return b.session.run("freeze", {std::string("RAM"), int64_t{0x800}, int64_t{1}, false, int64_t{0x5A}}, error).has_value() && b.seek(10); }},
		/* a property frozen: written at once, and before every frame */
		{"a property frozen", 20, 19, [&](HistoryBench &b) {
			return b.session.run("freezeProperty", {std::string("Steps"), std::string("7")}, error).has_value(); }},
		{"a property frozen, then played again from before", 30, 8, [&](HistoryBench &b) {
			return b.session.run("freezeProperty", {std::string("Steps"), std::string("7")}, error).has_value() && b.seek(10); }},
		{"memory written, as a script writes it", 20, 19, [&](HistoryBench &b) {
			return b.session.run("writeMemory", {std::string("RAM"), int64_t{0x800}, std::string("\x5A")}, error).has_value(); }},
		{"memory written on frame 0", 0, 0, [&](HistoryBench &b) {
			return b.session.run("writeMemory", {std::string("RAM"), int64_t{0x800}, std::string("\x5A")}, error).has_value(); }},
		{"memory written in the hex editor", 20, 19, [&](HistoryBench &b) {
			HexEditorViewModel hex(b.d, b.session);
			hex.watching.set(true);
			if (!b.d.until([&] { return !hex.domains.get().empty(); }, 20)) return false;
			hex.set("domain", std::string("RAM"), error);
			return b.d.until([&] { return hex.writable.get(); }, 20) && hex.run("poke", {int64_t{0x800}, std::string("5A")}, error).has_value(); }},
		{"a bus written", 20, 19, [&](HistoryBench &b) {
			bool ok = false;
			b.session.onMachineWait([&](ce_session *s) {
				const int32_t bus = onRam(s, "Bus");
				const uint8_t v = 0x5A;
				ok = bus >= 0 && ce_session_domain_write(s, bus, 4, &v, 1) == 1;
				ce_session_greenzone_invalidate(s, ce_session_frame(s));
			});
			return ok; }},
		{"a property written", 20, 19, [&](HistoryBench &b) {
			bool ok = false;
			b.session.onMachineWait([&](ce_session *s) {
				ok = property(s, "Steps", "7");
				ce_session_greenzone_invalidate(s, ce_session_frame(s));
			});
			return ok; }},
		{"a register written", 20, 19, [&](HistoryBench &b) {
			const bool ok = b.session.writeRegister(0, 7);
			b.session.onMachineWait([](ce_session *s) { ce_session_greenzone_invalidate(s, ce_session_frame(s)); });
			return ok; }},
		{"a core's window asked what it shows", 20, 40, [&](HistoryBench &b) {
			bool asked = false;
			b.session.onMachineWait([&](ce_session *s) {
				const std::string get = "{\"op\":\"get\",\"window\":\"monitor\"}";
				uint64_t len = 0;
				asked = ce_session_window_request(s, get.data(), get.size(), &len) != nullptr;
			});
			return asked; }},
		{"a core's window asked to set a value", 20, 19, [&](HistoryBench &b) {
			bool asked = false;
			b.session.onMachineWait([&](ce_session *s) {
				const std::string set = "{\"op\":\"set\",\"window\":\"monitor\",\"name\":\"stopAt\",\"value\":\"-1\"}";
				uint64_t len = 0;
				asked = ce_session_window_request(s, set.data(), set.size(), &len) != nullptr;
				ce_session_greenzone_invalidate(s, ce_session_frame(s));
			});
			return asked; }},
		/* loaded on frame 35, onto the frame it was kept on, 30 */
		{"a state a script loaded, made with another movie", 30, 29, [&](HistoryBench &b) {
			std::string id;
			if (!fromValue(b.session.run("saveCoreState", {}, error).value_or(Value{}), id) || id.empty()) return false;
			return flipUp(b, 25) && b.seek(35) && b.session.run("loadCoreState", {id}, error).has_value(); }},
	};
	for (const Change &c : changes)
	{
		const int was = failures;
		HistoryBench b(package, rom, "changed-machine");
		CHECK(playedForty(b) && b.seek(c.at));
		CHECK(c.make(b));
		b.session.onMachineWait([](ce_session *) {});
		CHECK(b.seek(40));
		/* this session keeps its states */
		CHECK(b.newest() == 40);
		b.session.unsaved.set(true);
		CHECK(b.save() && b.close() && b.open());
		/* the project keeps those from before it, and plays the rest as its movie does */
		CHECK(b.newest() == c.kept && (c.kept == 0 || b.loadedAsPlayed(c.kept)) && b.goneAsPlayed(40));
		if (failures != was) std::fprintf(stderr, "  (changed: %s; newest state %lld)\n", c.name, static_cast<long long>(b.newest()));
	}
	/* A branch played to after the change is not given a state: one made
	 * before, whose state is gone, stays without one */
	{
		HistoryBench b(package, rom, "changed-refresh");
		auto load = [&](int64_t index) {
			const int64_t was = b.branches.loads.get();
			b.branches.run("load", {index}, error);
			return b.d.until([&] { return b.branches.loads.get() > was && b.session.frame.get() == 40; }, 30) &&
				b.branches.status.get().find("replayed to") != std::string::npos;
		};
		CHECK(playedForty(b));
		CHECK(b.branches.run("create", {std::string("before")}, error).has_value());
		CHECK(b.d.until([&] { return b.branches.made.get() == 1; }, 30));
		CHECK(b.seek(20) && b.session.run("writeMemory", {std::string("RAM"), int64_t{0x800}, std::string("\x5A")}, error).has_value());
		CHECK(b.seek(40));
		std::error_code ec;
		for (const auto &e : fs::directory_iterator(b.cacheFolder() / "branches", ec))
			if (e.path().extension() == ".state") fs::remove(e.path(), ec);
		CHECK(b.seek(0) && load(0));
		CHECK(b.seek(0) && load(0));
	}
	/* A branch made before the change keeps its state; one made after has
	 * none, and loading it does not leave one (user-decided, 2026-12-02).
	 * Loading a state the movie made is not a change. */
	{
		HistoryBench b(package, rom, "changed-branches");
		/* what the branches say of the one just made */
		auto madeWithState = [&](int64_t n) {
			return b.d.until([&] { return b.branches.made.get() == n; }, 30) && b.branches.status.get().find("its state kept") != std::string::npos;
		};
		auto madeWithout = [&](int64_t n) {
			return b.d.until([&] { return b.branches.made.get() == n; }, 30) && b.branches.status.get().find("its state") == std::string::npos;
		};
		auto changedAt = [&] {
			int64_t at = -2;
			b.session.onMachineWait([&](ce_session *s) { at = ce_session_changed_at(s); });
			return at;
		};
		auto load = [&](int64_t index) {
			const int64_t was = b.branches.loads.get();
			b.branches.run("load", {index}, error);
			return b.d.until([&] { return b.branches.loads.get() > was && b.session.frame.get() == 40; }, 30);
		};
		/* what the branches say of the load: from the branch's own state, or played to */
		auto fromState = [&] { return b.branches.status.get().find("from its state") != std::string::npos; };
		auto playedTo = [&] { return b.branches.status.get().find("replayed to") != std::string::npos; };
		CHECK(playedForty(b));
		CHECK(b.branches.run("create", {std::string("before")}, error).has_value());
		CHECK(madeWithState(1));
		CHECK(b.seek(0) && load(0) && fromState() && changedAt() == -1);
		CHECK(b.seek(20) && b.session.run("writeMemory", {std::string("RAM"), int64_t{0x800}, std::string("\x5A")}, error).has_value());
		CHECK(b.seek(40) && changedAt() == 20);
		/* a branch's state is found by its time, frame and movie: a second
		 * later, so as not to be the first one's */
		b.wait(1.1);
		CHECK(b.branches.run("create", {std::string("after")}, error).has_value());
		CHECK(madeWithout(2));
		/* played to, it is not given one */
		CHECK(b.seek(0) && load(1) && playedTo());
		CHECK(b.seek(0) && load(1) && playedTo());
		/* opened again: the first from its state, the second played to */
		CHECK(b.save() && b.close() && b.open() && b.branches.count.get() == 2);
		b.ran = 0;
		CHECK(b.seek(0) && load(0) && fromState() && b.ran == 0 && b.ram() == b.played(b.movie(), 40));
		const bool again = b.seek(0) && load(1);
		CHECK(again && playedTo() && b.ram() == b.played(b.movie(), 40));
		if (!(again && playedTo())) std::fprintf(stderr, "  (the branch made after the change, loaded: %d, frame %lld: %s)\n", again,
			static_cast<long long>(b.session.frame.get()), b.branches.status.get().c_str());
		/* a state of the movie that does not load leaves the machine as it
		 * was before (frames played aside, say): a change; one that never
		 * reached the machine is not. Last: the machine is not played on */
		bool refused = false, untouched = false;
		const fs::path none = b.dir / "no-such.state";
		b.session.onMachineWait([&](ce_session *s) {
			untouched = ce_session_movie_state_load_file(s, none.string().c_str(), nullptr, 0, nullptr) == 2 && ce_session_changed_at(s) == -1;
			const uint8_t junk[16] = {1, 2, 3};
			refused = ce_session_load_movie_state(s, junk, sizeof junk) != 0 && ce_session_changed_at(s) == 40;
		});
		CHECK(untouched && refused);
	}
	return true;
}

/* what the status bar says beside a drive that swaps */
void driveMediaText()
{
	const std::vector<std::string> two{"Disc 1.iso", "Disc 2.iso"};
	CHECK(SessionViewModel::driveMediaShort(two, 0, 0) == "1/2 Disc 1.iso");
	CHECK(SessionViewModel::driveMediaShort(two, 1, 0) == "1/2 Disc 1.iso | selected 2/2 Disc 2.iso");
	CHECK(SessionViewModel::driveMediaLong("CD-ROM", two, 1, 0) == "CD-ROM - in the drive: 1/2 Disc 1.iso; selected, not inserted: 2/2 Disc 2.iso");
	CHECK(SessionViewModel::driveMediaShort(two, 1, -1) == "empty | selected 2/2 Disc 2.iso");
	CHECK(SessionViewModel::driveMediaLong("CD", two, 1, -1).rfind("CD - the drive is empty", 0) == 0);
	/* long names whole: the status bar cuts them only for want of room, in
	 * the middle (issue 545); four disks of one game read as four */
	const std::vector<std::string> hayate{"Zikusousakan Hayate (1994)(Altacia)(Disk 1 of 4)(Disk A).fdi",
		"Zikusousakan Hayate (1994)(Altacia)(Disk 2 of 4)(Disk B).fdi", "Zikusousakan Hayate (1994)(Altacia)(Disk 3 of 4)(Disk C).fdi",
		"Zikusousakan Hayate (1994)(Altacia)(Disk 4 of 4)(Disk D).fdi"};
	std::set<std::string> shown;
	for (int32_t i = 0; i < 4; i++)
	{
		const std::string text = SessionViewModel::driveMediaShort(hayate, i, i);
		CHECK(text == std::to_string(i + 1) + "/4 " + hayate[static_cast<size_t>(i)]);
		CHECK(text.size() >= 12 && text.compare(text.size() - 12, 12, std::string("(Disk ") + static_cast<char>('A' + i) + ").fdi") == 0);
		shown.insert(text);
	}
	CHECK(shown.size() == 4);
	CHECK(SessionViewModel::driveMediaLong("Floppy Disk", hayate, 1, 1).find(hayate[1]) != std::string::npos);
	/* a path is its file's name, and an index outside the list is not a name */
	CHECK(SessionViewModel::driveMediaShort({"/mnt/discs/game.iso"}, 0, 0) == "1/1 game.iso");
	CHECK(SessionViewModel::driveMediaShort({"a"}, 7, 7) == "?");
}

/* The machine waits for the window only when a script drew something new:
 * what scripts draw goes to the window at the end of every frame, and the
 * machine waited for the window to take it every frame, with nothing drawn
 * too, so a window slow for a moment slowed the game (issues 726, 734, 744) */
bool scriptsWaitToDraw(const char *package, const char *rom)
{
	const int before = failures;
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	GuiOverlayViewModel gui(d);
	LuaBridge lua;
	lua.add(session);
	lua.add(gui);
	int waits = 0;
	lua.toScripts = [&session](const std::function<void()> &job) { return session.onMachineThreadWait(job); };
	lua.toWindow = [&session, &waits](const std::function<void()> &job) {
		waits++;
		return session.onWindowWait(job);
	};
	session.setScriptTurns([&lua] { lua.frameStart(); }, [&lua] { lua.frameDone(); });
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	auto advance = [&](int64_t frames) {
		const int64_t to = session.frame.get() + frames;
		while (session.frame.get() < to)
		{
			const int64_t was = session.frame.get();
			session.run("frameAdvance", {}, error);
			if (!d.until([&] { return session.frame.get() > was; }, 20)) return false;
		}
		return true;
	};
	/* the first frame tells the window there is nothing; then nothing more */
	CHECK(advance(2));
	const int quiet = waits;
	CHECK(advance(30));
	std::printf("scripts wait to draw: 30 frames with no script waited for the window %d times\n", waits - quiet);
	CHECK(waits == quiet && gui.shapes.get() == "[]");
	/* a box drawn the same every frame: once */
	CHECK(lua.startCode("while true do gui.drawBox(1, 1, 5, 5) emu.frameadvance() end", "box", "", error) != 0);
	CHECK(advance(10));
	const int boxed = waits;
	CHECK(gui.shapes.get().find("rect") != std::string::npos);
	CHECK(advance(10));
	CHECK(waits == boxed);
	/* gone when the script stops */
	lua.stopAll();
	CHECK(advance(2));
	CHECK(gui.shapes.get() == "[]");
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	session.setScriptTurns({}, {});
	return failures == before;
}

/* The copy kept against a crash, every so many seconds while a project has
 * changes not saved (every second here): a movie and branches that have not
 * changed since the last copy are not written out and copied into the
 * project again (issue 744: a million frames and sixteen branches as long
 * stopped the machine every few seconds). A change to the movie is the
 * journal's: the copies after the first are the rest of the project alone,
 * and do not put the movie in the project at all (issue 746) */
bool longMovieKept(const char *package, const char *rom)
{
	const int before = failures;
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-long-kept-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		std::atomic<int> writes{0};
		session.beforeRecoveryWrite = [&] { writes++; };
		std::string error;
		session.recoveryFolder.set((dir / "recovery").string());
		session.crashCopySeconds.set(1);
		openGame(session, package, (dir / "walker.testrom").string(), error);
		CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 60));
		const auto &names = session.buttonNames();
		Buttons down;
		down.set(static_cast<size_t>(std::find(names.begin(), names.end(), "P1 Down") - names.begin()));
		constexpr int64_t kLength = 300000;
		inputs.resize(kLength);
		inputs.set(10, down);
		session.edited(0);
		/* four branches as long as the movie */
		std::vector<SessionViewModel::Branch> branches(4);
		for (size_t i = 0; i < branches.size(); i++)
		{
			branches[i].name = "Branch " + std::to_string(i + 1);
			branches[i].frame = 100;
			branches[i].text = inputs.text();
			branches[i].frames = kLength;
		}
		session.setBranches(branches);
		const fs::path project = dir / "walker.chimeraProject";
		CHECK(session.run("saveProject", {project.string()}, error).has_value());
		CHECK(d.until([&] { return session.projectPath.get() == project.string() && !session.unsaved.get(); }, 60));
		const fs::path snapshot = dir / "recovery" / session.projectId.get() / "snapshot.chimeraProject";
		session.markChanged();
		CHECK(d.until([&] { return writes.load() >= 1; }, 20));
		const int64_t fills = session.projectFillsForTests();
		CHECK(d.until([&] { return writes.load() >= 3; }, 30));
		const int64_t again = session.projectFillsForTests() - fills;
		std::printf("long movie: %d copies kept against a crash, the movie or branches put in the project %lld times after the first\n",
			writes.load(), static_cast<long long>(again));
		CHECK(again == 0);
		/* a change to the movie is in the journal, and the copies after it
		 * do not put the movie in the project */
		inputs.set(20, down);
		session.edited(20);
		const fs::path journal = snapshot.parent_path() / "work.journal";
		auto keptChange = [&] {
			ce_movie_log *log = ce_movie_log_new();
			const bool ok = ce_movie_log_journal_replay(log, journal.string().c_str()) >= 0 && ce_movie_log_count(log) == kLength &&
				ce_movie_log_entry(log, 20) != nullptr && std::string(ce_movie_log_entry(log, 20)) == std::string(ce_movie_log_entry(log, 10));
			ce_movie_log_free(log);
			return ok;
		};
		bool seen = false;
		for (int i = 0; i < 40 && !seen; i++)
		{
			d.until([] { return false; }, 0.5);
			seen = keptChange();
		}
		CHECK(seen);
		const int written = writes.load();
		CHECK(d.until([&] { return writes.load() >= written + 2; }, 30));
		CHECK(session.projectFillsForTests() - fills == 0);
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	}
	std::error_code ec;
	fs::remove_all(dir, ec);
	return failures == before;
}

/* What a copy kept against a crash costs while a long movie grows (issue
 * 746): a movie of a million frames (CHIMERA_COPY_FRAMES for another length)
 * and four branches as long, and a minute of frames at sixty a second (3,600)
 * put on its end before each copy. For each copy: the machine's time making
 * it, the time its own thread took to write it, the bytes of the files that
 * thread wrote, the bytes of a journal started again from the start, and
 * what the journal grew by. A measurement, not a check: it runs only by
 * itself, CHIMERA_TEST_ONLY=crashCopyCost */
bool crashCopyCost(const char *package, const char *rom)
{
	const int before = failures;
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("chimera-test-copy-cost-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);
	fs::copy_file(rom, dir / "walker.testrom");
	{
		ManualDispatcher d;
		InputLog inputs;
		SessionViewModel session(d, inputs);
		std::string error;
		session.recoveryFolder.set((dir / "recovery").string());
		/* every five seconds, as before issue 746 */
		session.crashCopySeconds.set(5);
		openGame(session, package, (dir / "walker.testrom").string(), error);
		CHECK(d.until([&] { return session.isOpen.get() && session.hasProject.get(); }, 60));
		/* input that compresses as a played movie's does, not a pattern: each
		 * frame's buttons drawn at random, the same each run */
		const size_t buttons = std::min<size_t>(session.buttonNames().size(), 8);
		uint64_t seed = 746;
		auto pressed = [&] {
			Buttons b;
			for (size_t i = 0; i < buttons; i++)
			{
				seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
				if ((seed >> 61) == 0) b.set(i);   /* one time in eight */
			}
			return b;
		};
		const char *frames = std::getenv("CHIMERA_COPY_FRAMES");
		const int64_t length = frames != nullptr ? std::atoll(frames) : 1000000;
		inputs.resize(length);
		for (int64_t f = 0; f < length; f++) inputs.set(f, pressed());
		session.edited(0);
		std::vector<SessionViewModel::Branch> branches(4);
		for (size_t i = 0; i < branches.size(); i++)
		{
			branches[i].name = "Branch " + std::to_string(i + 1);
			branches[i].frame = 100;
			branches[i].text = inputs.text();
			branches[i].frames = length;
		}
		session.setBranches(branches);
		const fs::path project = dir / "walker.chimeraProject";
		CHECK(session.run("saveProject", {project.string()}, error).has_value());
		CHECK(d.until([&] { return session.projectPath.get() == project.string() && !session.unsaved.get(); }, 120));
		const fs::path journal = dir / "recovery" / session.projectId.get() / "work.journal";
		auto sizeOf = [](const fs::path &f) {
			std::error_code ec;
			const uintmax_t n = fs::file_size(f, ec);
			return ec ? int64_t{0} : static_cast<int64_t>(n);
		};
		std::printf("crash copy cost: a movie of %lld frames, 4 branches as long, the project file %lld bytes\n",
			static_cast<long long>(length), static_cast<long long>(sizeOf(project)));
		session.markChanged();
		CHECK(d.until([&] { return session.keptCopyCostForTests().copies >= 1; }, 120));
		SessionViewModel::KeptCopyCost was = session.keptCopyCostForTests();
		std::printf("crash copy cost: copy 1 (the first): machine %.1f ms, write %.1f ms, %lld bytes written, journal started with %lld bytes\n",
			was.machineUs / 1000.0, was.writeUs / 1000.0, static_cast<long long>(was.bytes), static_cast<long long>(was.journalBytes));
		int64_t journalWas = sizeOf(journal);
		for (int copy = 2; copy <= 9; copy++)
		{
			const int64_t end = inputs.size();
			inputs.resize(end + 3600);
			for (int64_t f = end; f < end + 3600; f++) inputs.set(f, pressed());
			session.edited(end);
			if (!d.until([&] { return session.keptCopyCostForTests().copies > was.copies; }, 120))
			{
				CHECK(false);
				break;
			}
			const SessionViewModel::KeptCopyCost now = session.keptCopyCostForTests();
			const int64_t journalNow = sizeOf(journal);
			const int64_t restarted = now.journalBytes - was.journalBytes;
			std::printf("crash copy cost: copy %d, movie %lld frames: machine %.1f ms, write %.1f ms, %lld bytes written, "
				"journal %s %lld bytes\n",
				copy, static_cast<long long>(inputs.size()), (now.machineUs - was.machineUs) / 1000.0, (now.writeUs - was.writeUs) / 1000.0,
				static_cast<long long>(now.bytes - was.bytes), restarted > 0 ? "started again with" : "grew by",
				static_cast<long long>(restarted > 0 ? restarted : journalNow - journalWas));
			was = now;
			journalWas = journalNow;
		}
		session.run("close", {}, error);
		CHECK(d.until([&] { return !session.isOpen.get(); }, 60));
	}
	std::error_code ec;
	fs::remove_all(dir, ec);
	return failures == before;
}

/* A long movie costs the window no more each frame than a short one: what
 * the counters over the picture work out for a frame looks only at the frames
 * that changed (issue 734: the frame counter looked from the movie's end down
 * to its last input for every frame run, 58,000 frames each time in the
 * reporter's movie, and the game fell from 60 to 20 frames a second) */
bool longMovieCounters(const char *package, const char *rom)
{
	const int before = failures;
	ManualDispatcher d;
	InputLog inputs;
	SessionViewModel session(d, inputs);
	std::string error;
	openGame(session, package, std::string(rom), error);
	CHECK(d.until([&] { return session.isOpen.get(); }, 60));
	const auto &names = session.buttonNames();
	const size_t downAt = static_cast<size_t>(std::find(names.begin(), names.end(), "P1 Down") - names.begin());
	CHECK(downAt < names.size());
	Buttons down;
	down.set(downAt);
	session.showFrameCounter.set(true);
	/* 300,000 frames with input on frame 100 only */
	constexpr int64_t kLength = 300000;
	inputs.resize(kLength);
	inputs.set(100, down);
	session.edited(0);
	CHECK(d.until([&] { return inputs.size() == kLength && session.frameCounterText.get() == "0/100"; }, 20));
	/* fifty frames run for the first time, each one a change (its lag flag is new) */
	const int64_t looked = session.frameCounterLooksForTests();
	const auto start = std::chrono::steady_clock::now();
	for (int64_t f = 1; f <= 50; f++)
	{
		session.run("frameAdvance", {}, error);
		CHECK(d.until([&] { return session.frame.get() == f; }, 20));
	}
	const int64_t looks = session.frameCounterLooksForTests() - looked;
	std::printf("long movie: 50 frames run on a %lld-frame movie, the frame counter looked at %lld frames, %.3f s\n",
		static_cast<long long>(kLength), static_cast<long long>(looks),
		std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
	CHECK(session.frameCounterText.get() == "50/100");
	CHECK(looks <= 100);
	/* and it still follows the edits: an input further on is the last, and
	 * cleared, the one before it is again; with none left, none */
	inputs.set(200000, down);
	session.edited(200000);
	CHECK(d.until([&] { return session.frameCounterText.get() == "50/200000"; }, 20));
	inputs.set(200000, Buttons());
	session.edited(200000);
	CHECK(d.until([&] { return session.frameCounterText.get() == "50/100"; }, 20));
	inputs.set(100, Buttons());
	session.edited(100);
	CHECK(d.until([&] { return session.frameCounterText.get() == "50/0 (Finished)"; }, 20));
	/* the lag count with the machine far into the movie: going back costs
	 * no more than going on (it was counted again from frame 0) */
	session.turboSeek.set(true);
	constexpr int64_t kFar = 100000;
	session.run("seek", {kFar}, error);
	CHECK(d.until([&] { return session.frame.get() == kFar && session.seekingTo.get() == -1; }, 120));
	const int64_t lagReads = inputs.lagReadsForTests();
	for (int64_t back = 1; back <= 10; back++)
	{
		session.run("seek", {kFar - back * 100}, error);
		CHECK(d.until([&] { return session.frame.get() == kFar - back * 100 && session.seekingTo.get() == -1; }, 60));
	}
	const int64_t reads = inputs.lagReadsForTests() - lagReads;
	int64_t lags = 0;
	for (int64_t f = 0; f < session.frame.get(); f++) lags += inputs.lagAt(f) ? 1 : 0;
	std::printf("long movie: 10 steps back from frame %lld read %lld lag flags; %lld lag frames, counted %lld\n",
		static_cast<long long>(kFar), static_cast<long long>(reads), static_cast<long long>(lags), static_cast<long long>(session.lagCount.get()));
	CHECK(reads <= 1000);
	CHECK(session.lagCount.get() == lags);
	/* the running sums follow frames put in and taken out, and flags forgotten */
	{
		auto naive = [&](int64_t to) {
			int64_t n = 0;
			for (int64_t f = 0; f < to; f++) n += inputs.lagAt(f) ? 1 : 0;
			return n;
		};
		inputs.setLag(70, true);
		inputs.setLag(5000, true);
		inputs.insert(64, 3);
		inputs.setLag(65, true);
		bool same = true;
		for (int64_t to : {int64_t{0}, int64_t{1}, int64_t{63}, int64_t{64}, int64_t{66}, int64_t{67}, int64_t{74}, int64_t{5003}, int64_t{70000}, kFar + 10})
			same = same && inputs.lagsBefore(to) == naive(to);
		inputs.forgetLag(65);
		inputs.remove(64, 3);
		for (int64_t to : {int64_t{65}, int64_t{71}, int64_t{5001}, kFar})
			same = same && inputs.lagsBefore(to) == naive(to);
		CHECK(same);
	}
	std::printf("long movie: [%s]\n", session.frameCounterText.get().c_str());
	session.run("close", {}, error);
	CHECK(d.until([&] { return !session.isOpen.get(); }, 20));
	const bool kept = longMovieKept(package, rom), drawn = scriptsWaitToDraw(package, rom);
	return kept && drawn && failures == before;
}

/* The picture on its way to the window, at 1080p (issues 771 and 776): the
 * machine makes each picture outside the lock the window reads with, and the
 * window takes the picture's own pixels, not a copy, so neither waits out
 * the other's pass over 8 MB and the window copies nothing. Checked: two
 * readers of a picture hold the same pixels, what a reader holds is not
 * changed by the pictures after it, and blocks are used again. Printed, not held to a number (the
 * machine running the test is not the one running a game): what a picture
 * costs to hand over and to take, alone and with the other side busy. CHIMERA_TEST_ONLY=pictureHandover */
static bool pictureHandover()
{
	const int before = failures;
	const int32_t w = 1920, h = 1080;
	const size_t n = static_cast<size_t>(w) * h;
	std::vector<uint32_t> a(n), b(n);
	for (size_t i = 0; i < n; i++)
	{
		a[i] = static_cast<uint32_t>(i * 2654435761u) & 0x00FFFFFFu;
		b[i] = static_cast<uint32_t>(i * 40503u + 7u) & 0x7FFFFFFFu;
	}
	const auto opaque = [](const std::vector<uint32_t> &from) {
		std::vector<uint32_t> o(from);
		for (uint32_t &p : o) p |= 0xFF000000u;
		return o;
	};
	{
		Picture picture;
		picture.publish(a.data(), w, h, 0, 0);
		/* the window's way: the picture's own pixels, shared and not copied -
		 * two readers of one picture hold the same pixels - and what a reader
		 * holds stays the picture it took while the next ones are handed over
		 * (issue 776) */
		Picture::Frame window, same;
		std::shared_ptr<const std::vector<uint32_t>> held, again;
		CHECK(picture.takeIfNewer(0, window, held) && held != nullptr && *held == opaque(a));
		CHECK(picture.takeIfNewer(0, same, again) && again != nullptr && again->data() == held->data() && same.serial == window.serial);
		again.reset();
		for (int i = 0; i < 5; i++) picture.publish((i & 1) != 0 ? a.data() : b.data(), w, h, 0, 0);
		CHECK(window.width == w && window.height == h && window.pixels.empty() && *held == opaque(a));
		Picture::Frame shown;
		CHECK(picture.takeIfNewer(window.serial, shown) && shown.pixels == opaque(b) && shown.serial == window.serial + 5);
		held.reset();
		/* made in blocks it had already: a new 8 MB block a picture is memory
		 * faulted in page by page, and on Windows straight from the system */
		const uint64_t made = picture.blocksMade();
		for (int i = 0; i < 60; i++)
		{
			picture.publish((i & 1) != 0 ? a.data() : b.data(), w, h, 0, 0);
			CHECK(picture.takeIfNewer(shown.serial, shown) && shown.pixels.size() == n);
		}
		CHECK(picture.blocksMade() == made && made <= 3);
		if (picture.blocksMade() != made || made > 3) std::printf("  %llu blocks made for the first pictures, %llu for 60 more\n",
			(unsigned long long)made, (unsigned long long)(picture.blocksMade() - made));
	}

	/* the costs, 120 pictures each way, each side as fast as it can go; the
	 * machine's frame between two pictures stands in as 64 MB written, so a
	 * picture is not made in memory the last one left in the cache */
	const auto ms = [](std::chrono::steady_clock::time_point t0) {
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	};
	const int frames = 120;
	struct Cost { double mean = 0, most = 0; int count = 0; void add(double t) { mean += t; most = std::max(most, t); count++; } void done() { mean /= std::max(1, count); } };
	std::vector<uint8_t> frameWork(64u << 20);
	uint64_t blocks = 0;
	auto run = [&](bool publishing, bool taking, Cost &publish, Cost &take) {
		Picture picture;
		picture.publish(a.data(), w, h, 0, 0);
		std::atomic<bool> done{false};
		std::thread window;
		if (taking)
			window = std::thread([&] {
				Picture::Frame f;
				uint64_t have = 0;
				std::shared_ptr<const std::vector<uint32_t>> pixels;
				for (int i = 0; publishing ? !done.load() : i < frames; i++)
				{
					const auto t0 = std::chrono::steady_clock::now();
					/* the window's way: the newest one's own pixels */
					if (!picture.takeIfNewer(publishing ? have : 0, f, pixels)) continue;
					have = f.serial;
					take.add(ms(t0));
				}
			});
		if (publishing)
			for (int i = 0; i < frames; i++)
			{
				std::memset(frameWork.data(), i, frameWork.size());
				const auto t0 = std::chrono::steady_clock::now();
				picture.publish((i & 1) != 0 ? a.data() : b.data(), w, h, 0, 0);
				publish.add(ms(t0));
			}
		done = true;
		if (window.joinable()) window.join();
		blocks = picture.blocksMade();
		publish.done();
		take.done();
	};
	Cost alonePublish, aloneTake, bothPublish, bothTake, unused;
	run(true, false, alonePublish, unused);
	run(false, true, unused, aloneTake);
	run(true, true, bothPublish, bothTake);
	std::printf("1920x1080 picture: handed over in %.2f ms alone, %.2f ms (at most %.2f) while the window takes them; "
		"taken by the window in %.2f ms alone, %.2f ms (at most %.2f) while %d pictures are handed over, %d of them taken; %llu blocks made\n",
		alonePublish.mean, bothPublish.mean, bothPublish.most, aloneTake.mean, bothTake.mean, bothTake.most, frames, bothTake.count,
		(unsigned long long)blocks);
	return failures == before;
}

int main(int argc, char **argv)
{
	/* unbuffered: a run stopped for its time (a CI runner's) still shows what
	 * it printed before, as its errors already do */
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	/* one test of a machine alone, by its name, while working on it (the
	 * whole run is minutes): CHIMERA_TEST_ONLY=coreWindows */
	if (const char *only = std::getenv("CHIMERA_TEST_ONLY"); only != nullptr && argc >= 3)
	{
		const std::string name = only;
		bool ran = false;
		if (name == "coreWindows") ran = coreWindows(argv[1], argv[2]);
		else if (name == "longSeek") ran = longSeek(argv[1], argv[2]);
		else if (name == "speedAndSound") ran = speedAndSound(argv[1], argv[2]);
		else if (name == "newProjectWizard" && argc >= 7) ran = newProjectWizard(argv[1], argv[2], argv[6]);
		else if (name == "branchAfterReopen") ran = branchAfterReopen(argv[1], argv[2]);
		else if (name == "branchNumbers") ran = branchNumbers(argv[1], argv[2]);
		else if (name == "greenzoneOffRewind") ran = greenzoneOffRewind(argv[1], argv[2]);
		else if (name == "seekPastEndStart") ran = seekPastEndStart(argv[1], argv[2]);
		else if (name == "heldMemory") ran = heldMemory(argv[1], argv[2]);
		else if (name == "seekPastEndRows") ran = seekPastEndRows(argv[1], argv[2]);
		else if (name == "dragGoesBackOnce") ran = dragGoesBackOnce(argv[1], argv[2]);
		else if (name == "crashRecovery") ran = crashRecovery(argv[1], argv[2]);
		else if (name == "crashCopy") ran = crashCopy(argv[1], argv[2]);
		else if (name == "recoveryWaits") ran = recoveryWaits(argv[1], argv[2]);
		else if (name == "rebootKeepsUnsaved") ran = rebootKeepsUnsaved(argv[1], argv[2]);
		else if (name == "historyOfItsMovie") ran = historyOfItsMovie(argv[1], argv[2], argc >= 7 ? argv[6] : nullptr);
		else if (name == "branchOfOneMoment") ran = branchOfOneMoment(argv[1], argv[2]);
		else if (name == "branchStateByInput") ran = branchStateByInput(argv[1], argv[2]);
		else if (name == "historyKeepsNoChangedMachine") ran = historyKeepsNoChangedMachine(argv[1], argv[2]);
		else if (name == "customFirmware" && argc >= 9) ran = customFirmware(argv[2], argv[7], argv[8]);
		else if (name == "anyFirmware" && argc >= 5) ran = anyFirmware(argv[2], argv[3], argv[4]);
		else if (name == "anotherOpenEndsWait" && argc >= 8) ran = anotherOpenEndsWait(argv[1], argv[2], argv[7]);
		else if (name == "restartKeepsWork") ran = restartKeepsWork(argv[1], argv[2]);
		else if (name == "settingsFallBack" && argc >= 22) ran = settingsFallBack(argv[2], argv[21], false);
		else if (name == "settingsThatHang" && argc >= 22) ran = settingsFallBack(argv[2], argv[21], true);
		else if (name == "ramWatch") ran = ramWatch(argv[1], argv[2]);
		else if (name == "coreFunctions") ran = coreFunctions(argv[1], argv[2]);
		else if (name == "pianoRollEditing") ran = pianoRollEditing(argv[1], argv[2]);
		else if (name == "namelessProject" && argc >= 20) ran = namelessProject(argv[19], argv[2]);
		else if (name == "pathsConfig") pathsConfig(), ran = true;
		else if (name == "longMovieCounters") ran = longMovieCounters(argv[1], argv[2]);
		else if (name == "crashCopyCost") ran = crashCopyCost(argv[1], argv[2]);
		else if (name == "wideButtons" && argc >= 16) ran = wideButtons(argv[15], argv[2]);
		else if (name == "pictureHandover") ran = pictureHandover();
		else if (name == "firmware") firmware(), ran = true;
		else if (name == "toolWindows") toolWindows(), ran = true;
		else if (name == "mcpTools") mcpTools(), ran = true;
		else if (name == "performanceCores") performanceCores(), ran = true;
		else if (name == "scriptSpeed") scriptSpeed(), ran = true;
		else if (name == "reportSaveData" && argc >= 21) ran = reportSaveData(argv[20], argv[2]);
		else if (name == "saveZip" && argc >= 21) ran = saveZip(argv[20], argv[2]);
		else if (name == "newProjectWizard" && argc >= 7) ran = newProjectWizard(argv[1], argv[2], argv[6]);
		else std::printf("CHIMERA_TEST_ONLY: no test %s here\n", only);
		std::printf("%s: %d checks failed\n", only, failures);
		return ran && failures == 0 ? 0 : 1;
	}
	signalsAndProperties();
	registry();
	bindings();
	lua();
	frameColumnColours();
	playerEdges();
	pageCache();
	driveMediaText();
	longSeekEstimate();
	luaConsole();
	toolWindows();
	jsonNumbers();
	projectRendererChoice();
	stoppedReasonLayout();
	configStore();
	mcpTools();
	turboSeekDefault();
	longSeekTurboNote();
	longSeekQuestionSpeed();
	configNamesList();
	firmware();
	settingsByMachine();
	settingTypes();
	luaForAgent();
	performanceCores();
	scriptSpeed();
	keyPriority();
	padHotkeys();
	modifierRewrite();
	messagesConfig();
	displayFit();
	pathsConfig();
	dataFolder();
	precompiledModules();
	pianoRollWithoutAMachine();
	watchValues();
	themes();
	europeanClock();
	crashNotes();
	idleEye();
	nutMuxer();
	padFacesShown();
	const bool ranPads = gamepads();
	if (ranPads) padCatch();
	bool ranMachine = false;
	if (argc >= 3)
	{
		FILE *p = std::fopen(argv[1], "rb"), *r = std::fopen(argv[2], "rb");
		if (p != nullptr && r != nullptr)
		{
			ranMachine = machine(argv[1], argv[2]);
			ranMachine = ramSearch(argv[1], argv[2]) && ranMachine;
			ranMachine = settings(argv[1], argv[2]) && ranMachine;
			ranMachine = newProject(argv[1], argv[2]) && ranMachine;
			ranMachine = rerecordCount(argv[1], argv[2]) && ranMachine;
			ranMachine = wheelSeek(argv[1], argv[2]) && ranMachine;
			ranMachine = recordingMode(argv[1], argv[2]) && ranMachine;
			ranMachine = freezes(argv[1], argv[2]) && ranMachine;
			ranMachine = scriptsOnMachine(argv[1], argv[2]) && ranMachine;
			ranMachine = turnsReplacedWhileOneRuns(argv[1], argv[2]) && ranMachine;
			ranMachine = ramWatch(argv[1], argv[2]) && ranMachine;
			ranMachine = coreFunctions(argv[1], argv[2]) && ranMachine;
			ranMachine = hexEditor(argv[1], argv[2]) && ranMachine;
			ranMachine = pianoRollEditing(argv[1], argv[2]) && ranMachine;
			ranMachine = controlsAndHotkeys(argv[1], argv[2]) && ranMachine;
			ranMachine = greenzoneChoice(argv[1], argv[2]) && ranMachine;
			ranMachine = tastudioPanel(argv[1], argv[2]) && ranMachine;
			ranMachine = speedAndSound(argv[1], argv[2]) && ranMachine;
			ranMachine = overlay(argv[1], argv[2]) && ranMachine;
			ranMachine = pianoRollColumns(argv[1], argv[2]) && ranMachine;
			ranMachine = backupAndHistory(argv[1], argv[2]) && ranMachine;
			ranMachine = crashRecovery(argv[1], argv[2]) && ranMachine;
			ranMachine = recoveryWaits(argv[1], argv[2]) && ranMachine;
			ranMachine = rebootKeepsUnsaved(argv[1], argv[2]) && ranMachine;
			ranMachine = customizeOptions(argv[1], argv[2]) && ranMachine;
			ranMachine = greenzoneBudgets(argv[1], argv[2]) && ranMachine;
			ranMachine = scriptRegisters(argv[1], argv[2]) && ranMachine;
			ranMachine = macroTool(argv[1], argv[2]) && ranMachine;
			ranMachine = luaLibraries(argv[1], argv[2]) && ranMachine;
			ranMachine = luaParity(argv[1], argv[2]) && ranMachine;
			ranMachine = turboSeekCancel(argv[1], argv[2]) && ranMachine;
			ranMachine = encodeVideo(argv[1], argv[2]) && ranMachine;
			ranMachine = encodeFromPowerOn(argv[1], argv[2]) && ranMachine;
			ranMachine = luaTastudio(argv[1], argv[2]) && ranMachine;
			ranMachine = throttles(argv[1], argv[2]) && ranMachine;
			ranMachine = autoholdAndAutofire(argv[1], argv[2]) && ranMachine;
			ranMachine = helpMenu(argv[1], argv[2]) && ranMachine;
			ranMachine = mediaMaker() && ranMachine;
			ranMachine = cacheManager(argv[1], argv[2]) && ranMachine;
			ranMachine = tastudioSettings(argv[1], argv[2]) && ranMachine;
			ranMachine = branchAfterReopen(argv[1], argv[2]) && ranMachine;
			ranMachine = branchNumbers(argv[1], argv[2]) && ranMachine;
			ranMachine = historyOfItsMovie(argv[1], argv[2], argc >= 7 ? argv[6] : nullptr) && ranMachine;
			ranMachine = branchOfOneMoment(argv[1], argv[2]) && ranMachine;
			ranMachine = branchStateByInput(argv[1], argv[2]) && ranMachine;
			ranMachine = historyKeepsNoChangedMachine(argv[1], argv[2]) && ranMachine;
			if (argc >= 5) ranMachine = project(argv[1], argv[2], argv[3], argv[4]) && ranMachine;
			if (argc >= 5) ranMachine = otherBuild(argv[1], argv[2], argv[3]) && ranMachine;
			else std::printf("SKIP the project tests: no movies and goldens folders given\n");
			if (argc >= 6) ranMachine = openByKind(argv[1], argv[2], argv[5]) && ranMachine;
			else std::printf("SKIP choosing between cores: no second package given\n");
			if (argc >= 7) ranMachine = newProjectWizard(argv[1], argv[2], argv[6]) && ranMachine;
			if (argc >= 7) ranMachine = pianoRollAxes(argv[6], argv[2]) && ranMachine;
			if (argc >= 7) ranMachine = coreTools(argv[6], argv[2]) && ranMachine;
			else std::printf("SKIP New Project: no slots package given\n");
			if (argc >= 9) ranMachine = customFirmware(argv[2], argv[7], argv[8]) && ranMachine;
			else std::printf("SKIP custom firmware: no packages with a hashed firmware given\n");
			if (argc >= 8) ranMachine = anotherOpenEndsWait(argv[1], argv[2], argv[7]) && ranMachine;
			ranMachine = restartKeepsWork(argv[1], argv[2]) && ranMachine;
			if (argc >= 22) ranMachine = settingsFallBack(argv[2], argv[21], false) && ranMachine;
			if (argc >= 10) ranMachine = columnsMenu(argv[9], argv[2]) && ranMachine;
			if (argc >= 10) ranMachine = unboundPlayers(argv[9], argv[2]) && ranMachine;
			else std::printf("SKIP the Columns menu: no package with players and keys given\n");
			if (argc >= 11) ranMachine = coreMenu(argv[1], argv[2], argv[6], argv[10]) && ranMachine;
			else std::printf("SKIP the Emulator menu: no packages with tools of their own and that are games given\n");
			if (argc >= 12) ranMachine = firmwareWindow(argv[1], argv[6], argv[11], argv[8]) && ranMachine;
			else std::printf("SKIP the Firmware window: no package with many releases of one firmware given\n");
			if (argc >= 9) ranMachine = createForAgent(argv[1], argv[2], argv[7]) && ranMachine;
			if (argc >= 13) ranMachine = compileStep(argv[12], argv[2]) && ranMachine;
			else std::printf("SKIP the compile step: no compiling package given\n");
			if (argc >= 13) ranMachine = largeFileStep(argv[12], argc >= 9 ? argv[7] : nullptr) && ranMachine;
			if (argc >= 14) ranMachine = squarePixels(argv[1], argv[13], argv[2]) && ranMachine;
			if (argc >= 15) ranMachine = soundRate(argv[14], argv[2]) && ranMachine;
			if (argc >= 16) ranMachine = wideButtons(argv[15], argv[2]) && ranMachine;
			if (argc >= 17) ranMachine = shownColumns(argv[16], argv[1], argv[2]) && ranMachine;
			ranMachine = markerFrames(argv[1], argv[2]) && ranMachine;
			ranMachine = greenzoneOffRewind(argv[1], argv[2]) && ranMachine;
			/* seekPastEndStart and seekPastEndRows are tests of their own (source/ui/meson.build) */
			ranMachine = dragGoesBackOnce(argv[1], argv[2]) && ranMachine;
			ranMachine = listsWhilePlaying(argv[1], argv[2]) && ranMachine;
			ranMachine = longMovie(argv[1], argv[2]) && ranMachine;
			ranMachine = seekStopped(argv[1], argv[2]) && ranMachine;
			ranMachine = longSeek(argv[1], argv[2]) && ranMachine;
			if (argc >= 18) ranMachine = greenzoneNotKept(argv[1], argv[2], argv[17]) && ranMachine;
			if (argc >= 19) ranMachine = unpluggedControls(argv[18], argv[2]) && ranMachine;
			if (argc >= 20) ranMachine = namelessProject(argv[19], argv[2]) && ranMachine;
			if (argc >= 21) ranMachine = reportSaveData(argv[20], argv[2]) && ranMachine;
			if (argc >= 21) ranMachine = saveZip(argv[20], argv[2]) && ranMachine;
			ranMachine = coreWindows(argv[1], argv[2]) && ranMachine;
			if (argc >= 9) ranMachine = coreManager(argv[1], argv[6], argv[8]) && ranMachine;
			ranMachine = elsewherePackages(argv[1]) && ranMachine;
		}
		else
			std::printf("SKIP the machine tests: %s or %s is missing\n", argv[1], argv[2]);
		if (p) std::fclose(p);
		if (r) std::fclose(r);
	}
	else
		std::printf("SKIP the machine tests: no package and rom given\n");
	std::error_code scriptsGone;
	std::filesystem::remove_all(scriptFolder(), scriptsGone);
	std::printf("%d checks, %d failed%s%s\n", checks, failures, ranMachine ? "" : " (machine tests skipped)",
		ranPads ? "" : " (gamepad tests skipped)");
	return failures == 0 ? 0 : 1;
}

/* A file of the given size holding nothing (see its declaration). On Windows
 * the file is marked sparse and its end set by the system's own calls: a
 * plain one would take its whole size on the disk, and the C++ library of
 * the aarch64 build (llvm-mingw's libc++) sets a size of 2 GB or more wrong.
 * Here at the end, so that windows.h's names reach nothing else in this file */
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>
#endif

namespace {
bool makeLargeFile(const std::string &path, uint64_t size)
{
#ifdef _WIN32
	HANDLE h = CreateFileW(std::filesystem::path(path).wstring().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return false;
	DWORD got = 0;
	const bool sparse = DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &got, nullptr) != 0;
	LARGE_INTEGER end;
	end.QuadPart = static_cast<LONGLONG>(size);
	const bool sized = SetFilePointerEx(h, end, nullptr, FILE_BEGIN) != 0 && SetEndOfFile(h) != 0;
	CloseHandle(h);
	return sparse && sized;
#else
	std::ofstream(path, std::ios::binary).close();
	std::error_code ec;
	std::filesystem::resize_file(path, size, ec);
	return !ec;
#endif
}
} // namespace
