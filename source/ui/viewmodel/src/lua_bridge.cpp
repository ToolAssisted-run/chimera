#include "chimera/vm/lua_bridge.hpp"
#include "chimera/vm/tr.hpp"
#include "chimera/vm/config_names.hpp"
#include "chimera/vm/json.hpp"
#include "chimera/engine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string_view>
#include <thread>
#include <type_traits>

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

namespace chimera::vm {

int luaChimeraString(lua_State *L);

namespace {
/* __chimera_sleep(milliseconds, exact): the scripts' thread waits, as
 * Chimera's client.sleep makes its own wait; exact waits the last of it
 * out by the clock, as its exactsleep does */
/* __chimera_config_names(): the names client.getconfig gives the window's
 * settings (config_names.hpp) */
int configNames(lua_State *L)
{
	const std::string text = configNamesText();
	lua_pushlstring(L, text.data(), text.size());
	return 1;
}

/* __chimera_tr(key, ...): the key's text in the language in use, its %1 to
 * %9 the values after it, for the libraries' own errors and messages. It
 * holds no C++ object, and nothing in it raises a Lua error */
int trText(lua_State *L)
{
	const char *key = lua_tostring(L, 1);
	const char *args[9] = {};
	int32_t n = 0;
	for (int i = 2; i <= lua_gettop(L) && n < 9; i++)
	{
		const char *a = lua_tostring(L, i);
		args[n++] = a != nullptr ? a : "nil";
	}
	lua_pushstring(L, ce_text(key != nullptr ? key : "", -1, args, n));
	return 1;
}

/* __chimera_file_stamp(path): a number that changes when the file does (its
 * time and size), 0 when there is none: an image drawn with cache false is
 * read again once it changed */
int fileStamp(lua_State *L)
{
	std::error_code ec;
	const std::filesystem::path p = std::filesystem::u8path(luaL_checkstring(L, 1));
	const auto size = std::filesystem::file_size(p, ec);
	if (ec)
	{
		lua_pushinteger(L, 0);
		return 1;
	}
	const auto when = std::filesystem::last_write_time(p, ec).time_since_epoch().count();
	lua_pushinteger(L, static_cast<lua_Integer>((static_cast<uint64_t>(when) * 31 + size) & 0x3FFFFFFF) + 1);
	return 1;
}

int sleepFor(lua_State *L)
{
	const auto ms = static_cast<int64_t>(luaL_checknumber(L, 1));
	const bool exact = lua_toboolean(L, 2) != 0;
	if (ms <= 0) return 0;
	const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
	if (!exact)
	{
		/* at least that long: on Windows a sleep of between one and two of the
		 * system clock's ticks (15.6 ms) may end after one, so what is left is
		 * slept again */
		for (auto now = std::chrono::steady_clock::now(); now < until; now = std::chrono::steady_clock::now())
			std::this_thread::sleep_for(until - now);
		return 0;
	}
	while (until - std::chrono::steady_clock::now() > std::chrono::milliseconds(100)) std::this_thread::sleep_for(std::chrono::milliseconds(50));
	while (std::chrono::steady_clock::now() < until) std::this_thread::yield();
	return 0;
}
} // namespace

namespace {
const char *const kBridge = "chimera.bridge";
const char *const kModel = "chimera.viewmodel";

std::string utf8(const std::filesystem::path &p)
{
	const std::u8string u = p.u8string();
	return std::string(reinterpret_cast<const char *>(u.data()), u.size());
}

LuaBridge *bridgeOf(lua_State *L)
{
	lua_getfield(L, LUA_REGISTRYINDEX, kBridge);
	auto *b = static_cast<LuaBridge *>(lua_touserdata(L, -1));
	lua_pop(L, 1);
	return b;
}

std::string quoted(const std::string &s)
{
	std::string out = "\"";
	for (const char c : s)
	{
		if (c == '"' || c == '\\') { out += '\\'; out += c; }
		else if (c == '\n') out += "\\n";
		else if (static_cast<unsigned char>(c) < 0x20)
		{
			char buf[8];
			std::snprintf(buf, sizeof buf, "\\u%04x", c);
			out += buf;
		}
		else out += c;
	}
	return out + "\"";
}
} // namespace

template <class F>
auto LuaBridge::onScripts(F &&fn) const -> decltype(fn())
{
	using R = decltype(fn());
	if (!toScripts) return fn();
	if constexpr (std::is_void_v<R>)
	{
		toScripts([&] { fn(); });
	}
	else
	{
		std::optional<R> answer;
		toScripts([&] { answer.emplace(fn()); });
		return answer ? std::move(*answer) : R{};
	}
}

bool LuaBridge::atWindow(const std::function<void()> &fn) const
{
	/* while it runs, a stop asked is the script's own (askStop) */
	const int64_t script = current_;
	const auto call = [&] {
		const int64_t was = windowCallOf_.exchange(script);
		fn();
		windowCallOf_.store(was);
	};
	if (!toWindow)
	{
		call();
		return true;
	}
	return toWindow(call);
}

LuaBridge::LuaBridge() : L_(luaL_newstate())
{
	luaL_openlibs(L_);
	lua_pushlightuserdata(L_, this);
	lua_setfield(L_, LUA_REGISTRYINDEX, kBridge);
	/* no check while no stop waits: the main thread (the console's line,
	 * the functions scripts register) is one the check can be put on */
	knowState(L_, true);

	/* a view model in Lua: a userdata holding its pointer, read and written by name */
	luaL_newmetatable(L_, kModel);
	lua_pushcfunction(L_, &LuaBridge::index);
	lua_setfield(L_, -2, "__index");
	lua_pushcfunction(L_, &LuaBridge::newIndex);
	lua_setfield(L_, -2, "__newindex");
	lua_pop(L_, 1);

	std::error_code ec;
	home_ = utf8(std::filesystem::current_path(ec));

	lua_newtable(L_);
	lua_setglobal(L_, "chimera");
	lua_pushcfunction(L_, &LuaBridge::write);
	lua_setglobal(L_, "__chimera_write");
	lua_pushcfunction(L_, &LuaBridge::enter);
	lua_setglobal(L_, "__chimera_enter");
	lua_pushcfunction(L_, &LuaBridge::folder);
	lua_setglobal(L_, "__chimera_folder");
	lua_pushcfunction(L_, &LuaBridge::scriptEnv);
	lua_setglobal(L_, "__chimera_script_env");
	/* bizstring's work (lua_strings.cpp) */
	lua_pushcfunction(L_, &luaChimeraString);
	lua_setglobal(L_, "__chimera_string");
	lua_pushcfunction(L_, &sleepFor);
	lua_setglobal(L_, "__chimera_sleep");
	lua_pushcfunction(L_, &fileStamp);
	lua_setglobal(L_, "__chimera_file_stamp");
	lua_pushcfunction(L_, &configNames);
	lua_setglobal(L_, "__chimera_config_names");
	/* taken by the libraries into a local of theirs, and gone from the globals */
	lua_pushcfunction(L_, &trText);
	lua_setglobal(L_, "__chimera_tr");
	lua_pushinteger(L_, 0);
	lua_setglobal(L_, "__chimera_script");
	/* Chimera's libraries, a layer of Lua over the view models */
	const char *libraries = luaLibraries();
	if (luaL_loadbuffer(L_, libraries, std::char_traits<char>::length(libraries), "@chimera-libraries") != LUA_OK ||
		lua_pcall(L_, 0, 0, 0) != LUA_OK)
	{
		std::fprintf(stderr, "lua: the libraries did not load: %s\n", lua_tostring(L_, -1) != nullptr ? lua_tostring(L_, -1) : "?");
		lua_pop(L_, 1);
	}
	armer_ = std::thread([this] { armWhileAsked(); });
}

LuaBridge::~LuaBridge()
{
	{
		std::lock_guard<std::mutex> lock(armM_);
		armQuit_ = true;
	}
	armCv_.notify_all();
	armer_.join();
	lua_close(L_);
}

void LuaBridge::add(ViewModel &vm)
{
	models_.push_back(&vm);
	lua_getglobal(L_, "chimera");
	*static_cast<ViewModel **>(lua_newuserdatauv(L_, sizeof(ViewModel *), 0)) = &vm;
	luaL_setmetatable(L_, kModel);
	lua_setfield(L_, -2, vm.name().c_str());
	lua_pop(L_, 1);
}

void LuaBridge::push(lua_State *L, const Value &v)
{
	if (const bool *b = std::get_if<bool>(&v)) lua_pushboolean(L, *b);
	else if (const int64_t *i = std::get_if<int64_t>(&v)) lua_pushinteger(L, static_cast<lua_Integer>(*i));
	else if (const double *d = std::get_if<double>(&v)) lua_pushnumber(L, *d);
	else if (const std::string *s = std::get_if<std::string>(&v)) lua_pushlstring(L, s->data(), s->size());
	else lua_pushnil(L);
}

bool LuaBridge::read(lua_State *L, int at, Value &out)
{
	switch (lua_type(L, at))
	{
	case LUA_TNIL: out = std::monostate{}; return true;
	case LUA_TBOOLEAN: out = lua_toboolean(L, at) != 0; return true;
	case LUA_TNUMBER:
		if (lua_isinteger(L, at)) out = static_cast<int64_t>(lua_tointeger(L, at));
		else out = static_cast<double>(lua_tonumber(L, at));
		return true;
	case LUA_TSTRING:
	{
		size_t n = 0;
		const char *s = lua_tolstring(L, at, &n);
		out = std::string(s, n);
		return true;
	}
	default: return false;
	}
}

/* Lua reports an error by jumping out of the C function (longjmp), past any
 * C++ object's destructor. So each function below does its C++ work in an
 * inner block, leaves the message on the Lua stack, and raises it only once
 * that block has ended. */

int LuaBridge::index(lua_State *L)
{
	ViewModel *vm = *static_cast<ViewModel **>(luaL_checkudata(L, 1, kModel));
	const char *k = luaL_checkstring(L, 2);
	bool failed = false;
	{
		const std::string key = k;
		const LuaBridge *b = bridgeOf(L);
		const ViewModel::PropertyInfo *property = nullptr;
		for (const auto &p : vm->properties())
			if (p.name == key) property = &p;
		if (property != nullptr)
		{
			/* the machine's own answer where it has one, else the window's */
			Value v;
			if (property->scriptSide && b->toWindow)
				v = property->scriptSide();
			else if (!b->atWindow([&] { v = property->get(); }))
			{
				lua_pushstring(L, tr("lua.window_closing", {vm->name() + "." + key}).c_str());
				failed = true;
			}
			if (!failed) push(L, v);
		}
		else
		{
			bool command = false;
			for (const auto &c : vm->commands()) command = command || c.name == key;
			if (command)
			{
				/* the command as a function, holding its view model and name */
				lua_pushlightuserdata(L, vm);
				lua_pushstring(L, key.c_str());
				lua_pushcclosure(L, &LuaBridge::call, 2);
			}
			else
			{
				lua_pushstring(L, tr("lua.no_member", {vm->name(), key}).c_str());
				failed = true;
			}
		}
	}
	return failed ? lua_error(L) : 1;
}

int LuaBridge::newIndex(lua_State *L)
{
	ViewModel *vm = *static_cast<ViewModel **>(luaL_checkudata(L, 1, kModel));
	const char *k = luaL_checkstring(L, 2);
	bool failed = false;
	{
		const std::string key = k;
		Value v;
		std::string error;
		if (!read(L, 3, v)) error = tr("lua.cannot_be", {vm->name() + "." + key, luaL_typename(L, 3)});
		else if (!bridgeOf(L)->atWindow([&] { vm->set(key, v, error); })) error = tr("lua.window_closing", {vm->name() + "." + key});
		if (!error.empty())
		{
			lua_pushstring(L, error.c_str());
			failed = true;
		}
	}
	return failed ? lua_error(L) : 0;
}

int LuaBridge::call(lua_State *L)
{
	auto *vm = static_cast<ViewModel *>(lua_touserdata(L, lua_upvalueindex(1)));
	const int argc = lua_gettop(L);
	bool failed = false;
	{
		const std::string name = lua_tostring(L, lua_upvalueindex(2));
		Args args;
		std::string error;
		for (int i = 1; i <= argc && error.empty(); i++)
		{
			Value v;
			if (!read(L, i, v))
				error = tr("lua.argument_cannot_be", {vm->name() + "." + name, std::to_string(i), luaL_typename(L, i)});
			args.push_back(std::move(v));
		}
		std::optional<Value> result;
		const LuaBridge *b = bridgeOf(L);
		const ViewModel::CommandInfo *command = nullptr;
		for (const auto &c : vm->commands())
			if (c.name == name) command = &c;
		if (!error.empty())
		{
		}
		else if (command != nullptr && command->scriptSide && b->toWindow)
		{
			/* the machine's own work, done here on its thread */
			Value v = command->run(args, error);
			if (error.empty()) result = std::move(v);
		}
		else if (!b->atWindow([&] { result = vm->run(name, args, error); }))
			error = tr("lua.window_closing", {vm->name() + "." + name});
		if (result) push(L, *result);
		else
		{
			lua_pushstring(L, error.c_str());
			failed = true;
		}
	}
	return failed ? lua_error(L) : 1;
}

/* text as it is written, line ends and all (console.write) */
int LuaBridge::write(lua_State *L)
{
	size_t n = 0;
	const char *s = luaL_checklstring(L, 1, &n);
	bridgeOf(L)->writeText(std::string(s, n));
	return 0;
}

/* __chimera_enter(script): the libraries call a script's function as that script */
int LuaBridge::enter(lua_State *L)
{
	const auto id = static_cast<int64_t>(luaL_checkinteger(L, 1));
	lua_pushinteger(L, static_cast<lua_Integer>(bridgeOf(L)->enterScript(id)));
	return 1;
}

/* __chimera_folder(): the folder of the script whose code runs, where its relative paths start */
int LuaBridge::folder(lua_State *L)
{
	LuaBridge *b = bridgeOf(L);
	const Script *s = b->find(b->current_);
	const std::string f = s != nullptr && !s->directory.empty() ? s->directory : b->home_;
	lua_pushlstring(L, f.data(), f.size());
	return 1;
}

namespace {
bool isUserLuaFrame(const lua_Debug &ar)
{
	if (ar.what == nullptr || std::strcmp(ar.what, "C") == 0) return false;
	if (ar.source != nullptr && std::strcmp(ar.source, "@chimera-libraries") == 0) return false;
	return true;
}

bool isVisibleName(const char *name)
{
	return name != nullptr && name[0] != '\0' && name[0] != '(' && std::strcmp(name, "_ENV") != 0;
}
} // namespace

/* __chimera_script_env(id): a live proxy _ENV table over a running or paused
 * script's active coroutine locals/upvalues and registered-callback upvalues,
 * falling back to _G (issue 876). */
int LuaBridge::scriptEnv(lua_State *L)
{
	const lua_Integer targetId = luaL_checkinteger(L, 1);
	lua_newtable(L);
	lua_newtable(L);
	lua_pushinteger(L, targetId);
	lua_pushcclosure(L, &LuaBridge::scriptEnvIndex, 1);
	lua_setfield(L, -2, "__index");
	lua_pushinteger(L, targetId);
	lua_pushcclosure(L, &LuaBridge::scriptEnvNewIndex, 1);
	lua_setfield(L, -2, "__newindex");
	lua_setmetatable(L, -2);
	return 1;
}

int LuaBridge::scriptEnvIndex(lua_State *L)
{
	LuaBridge *b = bridgeOf(L);
	const auto targetId = static_cast<int64_t>(lua_tointeger(L, lua_upvalueindex(1)));
	if (b != nullptr && lua_type(L, 2) == LUA_TSTRING)
	{
		const char *want = lua_tostring(L, 2);
		if (isVisibleName(want))
		{
			const Script *s = b->find(targetId);
			/* 1. Active coroutine stack frames (innermost user Lua frame outward):
			 * locals first (last matching index wins for block shadowing), then upvalues */
			if (s != nullptr && s->co != nullptr && s->co != L)
			{
				lua_State *co = s->co;
				const int coTop = lua_gettop(co);
				if (lua_checkstack(co, 4))
				{
					for (int level = 0;; level++)
					{
						lua_Debug ar{};
						if (!lua_getstack(co, level, &ar)) break;
						if (!lua_getinfo(co, "Sf", &ar)) break;
						if (isUserLuaFrame(ar))
						{
							int foundLocal = 0;
							for (int idx = 1;; idx++)
							{
								const char *lname = lua_getlocal(co, &ar, idx);
								if (lname == nullptr) break;
								lua_pop(co, 1);
								if (isVisibleName(lname) && std::strcmp(lname, want) == 0) foundLocal = idx;
							}
							if (foundLocal != 0)
							{
								lua_getlocal(co, &ar, foundLocal);
								lua_xmove(co, L, 1);
								lua_settop(co, coTop);
								return 1;
							}
							const int fnIdx = lua_gettop(co);
							for (int u = 1;; u++)
							{
								const char *uname = lua_getupvalue(co, fnIdx, u);
								if (uname == nullptr) break;
								if (isVisibleName(uname) && std::strcmp(uname, want) == 0)
								{
									lua_xmove(co, L, 1);
									lua_settop(co, coTop);
									return 1;
								}
								lua_pop(co, 1);
							}
						}
						lua_settop(co, coTop);
					}
				}
				lua_settop(co, coTop);
			}
			/* 2. Upvalues of callbacks registered by this script (covers event-driven
			 * scripts whose main coroutine already returned) */
			const int base = lua_gettop(L);
			lua_getglobal(L, "__chimera_script_callbacks");
			if (lua_isfunction(L, -1))
			{
				lua_pushinteger(L, static_cast<lua_Integer>(targetId));
				if (lua_pcall(L, 1, 1, 0) == LUA_OK && lua_istable(L, -1))
				{
					const int tblIdx = lua_gettop(L);
					const lua_Unsigned n = lua_rawlen(L, tblIdx);
					for (lua_Unsigned i = 1; i <= n; i++)
					{
						lua_rawgeti(L, tblIdx, static_cast<lua_Integer>(i));
						if (lua_isfunction(L, -1))
						{
							const int fnIdx = lua_gettop(L);
							for (int u = 1;; u++)
							{
								const char *uname = lua_getupvalue(L, fnIdx, u);
								if (uname == nullptr) break;
								if (isVisibleName(uname) && std::strcmp(uname, want) == 0)
								{
									lua_replace(L, base + 1);
									lua_settop(L, base + 1);
									return 1;
								}
								lua_pop(L, 1);
							}
						}
						lua_pop(L, 1);
					}
				}
			}
			lua_settop(L, base);
		}
	}
	/* 3. Globals and Chimera libraries */
	lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
	lua_pushvalue(L, 2);
	lua_gettable(L, -2);
	return 1;
}

int LuaBridge::scriptEnvNewIndex(lua_State *L)
{
	LuaBridge *b = bridgeOf(L);
	const auto targetId = static_cast<int64_t>(lua_tointeger(L, lua_upvalueindex(1)));
	if (b != nullptr && lua_type(L, 2) == LUA_TSTRING)
	{
		const char *want = lua_tostring(L, 2);
		if (isVisibleName(want))
		{
			const Script *s = b->find(targetId);
			if (s != nullptr && s->co != nullptr && s->co != L)
			{
				lua_State *co = s->co;
				const int coTop = lua_gettop(co);
				if (lua_checkstack(co, 4))
				{
					for (int level = 0;; level++)
					{
						lua_Debug ar{};
						if (!lua_getstack(co, level, &ar)) break;
						if (!lua_getinfo(co, "Sf", &ar)) break;
						if (isUserLuaFrame(ar))
						{
							int foundLocal = 0;
							for (int idx = 1;; idx++)
							{
								const char *lname = lua_getlocal(co, &ar, idx);
								if (lname == nullptr) break;
								lua_pop(co, 1);
								if (isVisibleName(lname) && std::strcmp(lname, want) == 0) foundLocal = idx;
							}
							if (foundLocal != 0)
							{
								lua_pushvalue(L, 3);
								lua_xmove(L, co, 1);
								lua_setlocal(co, &ar, foundLocal);
								lua_settop(co, coTop);
								return 0;
							}
							const int fnIdx = lua_gettop(co);
							for (int u = 1;; u++)
							{
								const char *uname = lua_getupvalue(co, fnIdx, u);
								if (uname == nullptr) break;
								lua_pop(co, 1);
								if (isVisibleName(uname) && std::strcmp(uname, want) == 0)
								{
									lua_pushvalue(L, 3);
									lua_xmove(L, co, 1);
									lua_setupvalue(co, fnIdx, u);
									lua_settop(co, coTop);
									return 0;
								}
							}
						}
						lua_settop(co, coTop);
					}
				}
				lua_settop(co, coTop);
			}
			const int base = lua_gettop(L);
			lua_getglobal(L, "__chimera_script_callbacks");
			if (lua_isfunction(L, -1))
			{
				lua_pushinteger(L, static_cast<lua_Integer>(targetId));
				if (lua_pcall(L, 1, 1, 0) == LUA_OK && lua_istable(L, -1))
				{
					const int tblIdx = lua_gettop(L);
					const lua_Unsigned n = lua_rawlen(L, tblIdx);
					for (lua_Unsigned i = 1; i <= n; i++)
					{
						lua_rawgeti(L, tblIdx, static_cast<lua_Integer>(i));
						if (lua_isfunction(L, -1))
						{
							const int fnIdx = lua_gettop(L);
							for (int u = 1;; u++)
							{
								const char *uname = lua_getupvalue(L, fnIdx, u);
								if (uname == nullptr) break;
								lua_pop(L, 1);
								if (isVisibleName(uname) && std::strcmp(uname, want) == 0)
								{
									lua_pushvalue(L, 3);
									lua_setupvalue(L, fnIdx, u);
									lua_settop(L, base);
									return 0;
								}
							}
						}
						lua_pop(L, 1);
					}
				}
			}
			lua_settop(L, base);
		}
	}
	lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
	lua_pushvalue(L, 2);
	lua_pushvalue(L, 3);
	lua_settable(L, -3);
	return 0;
}

void LuaBridge::log(const std::string &line) { writeText(line + "\n"); }

void LuaBridge::writeText(const std::string &text)
{
	written_++;
	if (onWrite)
	{
		atWindow([&] { onWrite(text); });
		return;
	}
	partial_ += text;
	size_t at = 0;
	std::vector<std::string> lines;
	for (size_t nl = partial_.find('\n'); nl != std::string::npos; nl = partial_.find('\n', at))
	{
		lines.push_back(partial_.substr(at, nl - at));
		at = nl + 1;
	}
	partial_.erase(0, at);
	if (onLog && !lines.empty())
		atWindow([&] {
			for (const std::string &line : lines) onLog(line);
		});
}

int64_t LuaBridge::enterScript(int64_t id)
{
	const int64_t was = current_;
	if (id == was) return was;
	current_ = id;
	lua_pushinteger(L_, static_cast<lua_Integer>(id));
	lua_setglobal(L_, "__chimera_script");
	/* the working folder is the script's while its code runs, as Chimera's
	 * sandbox makes it, so that its dofile, require and io.open find files
	 * beside it */
	const Script *s = find(id);
	const std::filesystem::path folder = std::filesystem::u8path(s != nullptr && !s->directory.empty() ? s->directory : home_);
	std::error_code ec;
	if (!folder.empty() && std::filesystem::current_path(ec) != folder) std::filesystem::current_path(folder, ec);
	return was;
}

LuaBridge::Script *LuaBridge::find(int64_t id)
{
	for (Script &s : scripts_)
		if (s.id == id) return &s;
	return nullptr;
}

int64_t LuaBridge::start(const std::string &path, std::string &error)
{
	return onScripts([&] { return startHere(path, error); });
}

int64_t LuaBridge::startHere(const std::string &path, std::string &error)
{
	std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
	if (!in)
	{
		error = tr("lua.cannot_access", {path});
		return 0;
	}
	std::stringstream ss;
	ss << in.rdbuf();
	const std::filesystem::path p = std::filesystem::absolute(std::filesystem::u8path(path));
	return startCodeHere(ss.str(), utf8(p.filename()), utf8(p.parent_path()), error);
}

int64_t LuaBridge::startCode(const std::string &code, const std::string &chunkName, const std::string &directory, std::string &error)
{
	return onScripts([&] { return startCodeHere(code, chunkName, directory, error); });
}

/* A stop asked from another thread lives until the scripts' thread has
 * taken the job that asked it and no Lua code runs there any more: that job
 * may be done inside a window call of the very code to stop, which must
 * still stop at its next check once the call returns. */
void LuaBridge::askStop(int64_t script, bool everything)
{
	/* asked by a script's own call (it is waiting for the window): nothing
	 * else runs, and its code stops where it waits next, as before */
	if (windowCallOf_.load() != kNoScript) return;
	{
		std::lock_guard<std::mutex> lock(stopM_);
		stopMessage_ = tr("lua.stopped_while_running");
		if (everything) stopEverything_ = Stop::Asked;
		else stopIds_[script] = Stop::Asked;
		stopsAsked_.store(true);
	}
	/* the bridge's own thread puts the check on if the stop waits: take armM_
	 * briefly so a wake-up cannot land between armWhileAsked's check and wait */
	{
		std::lock_guard<std::mutex> lock(armM_);
	}
	armCv_.notify_all();
}

void LuaBridge::stopTaken(int64_t script, bool everything)
{
	{
		std::lock_guard<std::mutex> lock(stopM_);
		if (everything && stopEverything_ == Stop::Asked) stopEverything_ = Stop::Taken;
		if (const auto at = stopIds_.find(script); !everything && at != stopIds_.end()) at->second = Stop::Taken;
	}
	if (luaDepth_ == 0) dropTakenStops();
}

void LuaBridge::dropTakenStops()
{
	std::lock_guard<std::mutex> lock(stopM_);
	if (stopEverything_ == Stop::Taken) stopEverything_ = Stop::None;
	std::erase_if(stopIds_, [](const auto &at) { return at.second == Stop::Taken; });
	stopsAsked_.store(stopEverything_ != Stop::None || !stopIds_.empty());
	/* every stop over: the check comes off, and its cost with it */
	if (!stopsAsked_.load()) disarm();
}

void LuaBridge::knowState(lua_State *L, bool known)
{
	if (L == nullptr) return;
	std::lock_guard<std::mutex> lock(statesM_);
	if (known) states_.insert(L);
	else states_.erase(L);
}

void LuaBridge::disarm()
{
	std::lock_guard<std::mutex> lock(statesM_);
	for (lua_State *L : states_)
	{
		const lua_Hook hook = lua_gethook(L);
		if (hook == &LuaBridge::stopCheck || (hook == nullptr && lua_gethookmask(L) != 0))
			lua_sethook(L, nullptr, 0, 0);
	}
}

LuaBridge::Running::Running(LuaBridge &b) : b_(b) { b_.luaDepth_++; }

LuaBridge::Running::~Running()
{
	if (--b_.luaDepth_ == 0 && b_.stopsAsked_.load()) b_.dropTakenStops();
}

void LuaBridge::interrupt()
{
	askStop(0, true);
	/* the scripts' thread takes this job only once the code that ran has stopped */
	onScripts([&] { stopTaken(0, true); });
}

void LuaBridge::stopCheck(lua_State *L, lua_Debug *ar)
{
	LuaBridge *b = bridgeOf(L);
	if (b == nullptr) return;
	bool asked = false;
	if (b->stopsAsked_.load())
	{
		std::lock_guard<std::mutex> lock(b->stopM_);
		asked = b->stopEverything_ != Stop::None || b->stopIds_.count(b->current_) != 0;
	}
	/* a script being stopped runs its OnExit functions to their end */
	if (asked)
		if (const Script *s = b->find(b->current_); s != nullptr && s->state == State::Stopped) asked = false;
	if (!asked)
	{
		/* put on for a stop: off once every stop is over (a thread made
		 * while it was on took it too), kept while one still waits */
		if (lua_gethook(L) == &LuaBridge::stopCheck)
		{
			if (!b->stopsAsked_.load()) lua_sethook(L, nullptr, 0, 0);
			return;
		}
		/* run_lua's clock: back to a look every kStopCheckEvery instructions */
		if (lua_gethookcount(L) != kStopCheckEvery) lua_sethook(L, lua_gethook(L), LUA_MASKCOUNT, kStopCheckEvery);
		return;
	}
	/* from now on the check runs at every instruction, so code that catches
	 * the error (pcall) is stopped again at its next instruction */
	if (lua_gethookcount(L) != 1) lua_sethook(L, lua_gethook(L), LUA_MASKCOUNT, 1);
	/* the libraries' own code (callNamed, between one function and the
	 * next) goes on to where the script's code runs again, or to its end */
	if (lua_getinfo(L, "S", ar) != 0 && ar->source != nullptr && std::strcmp(ar->source, "@chimera-libraries") == 0) return;
	/* copied out before pushing so neither stopM_ nor a stack C++ object is
	 * live across lua_pushstring's GC or lua_error's longjmp */
	thread_local std::string tStopMessage;
	{
		std::lock_guard<std::mutex> lock(b->stopM_);
		tStopMessage = b->stopMessage_;
	}
	lua_pushlstring(L, tStopMessage.data(), tStopMessage.size());
	lua_error(L);
}

namespace
{
/* run_lua's clock, on the scripts' thread: when its code must have ended */
thread_local std::chrono::steady_clock::time_point tAgentDeadline;
/* what it says when it stops the code, made beforehand: luaL_error does not return */
thread_local std::string tAgentOutOfTime;

/* every 10,000 instructions of run_lua's code: a stop asked, as in every
 * script; past its time, it is stopped */
void agentClock(lua_State *L, lua_Debug *ar)
{
	LuaBridge::stopCheck(L, ar);
	if (std::chrono::steady_clock::now() < tAgentDeadline) return;
	luaL_error(L, "%s", tAgentOutOfTime.c_str());
}
} // namespace

/* The check put on from this thread, while a stop waits that the scripts'
 * thread has not taken: kArmAfter after it is asked (a script that waits
 * for frames takes it before then, and nothing is put on), then again every
 * kArmAgain, as one write from another thread can be missed, until every
 * stop is over. This is lua_sethook from a thread that does not run the
 * code, as Lua's own Windows interpreter does on Ctrl+C: see the design log,
 * "Stop ends a running script whose code never waits, at no cost while
 * nothing waits", for what can go wrong. */
void LuaBridge::armWhileAsked()
{
	std::unique_lock<std::mutex> lock(armM_);
	for (;;)
	{
		armCv_.wait(lock, [this] { return armQuit_ || stopsAsked_.load(); });
		if (armQuit_) return;
		if (armCv_.wait_for(lock, kArmAfter, [this] { return armQuit_ || !stopsAsked_.load(); }))
			continue;
		while (!armQuit_ && stopsAsked_.load())
		{
			{
				std::lock_guard<std::mutex> states(statesM_);
				/* looked at again with the states held: a stop over now was disarmed, or is disarmed after this */
				if (stopsAsked_.load())
					for (lua_State *L : states_)
						if (lua_gethook(L) != &agentClock) lua_sethook(L, &LuaBridge::stopCheck, LUA_MASKCOUNT, 1);
			}
			armCv_.wait_for(lock, kArmAgain, [this] { return armQuit_ || !stopsAsked_.load(); });
		}
	}
}

int LuaBridge::hooksLeft() const
{
	return onScripts([this] {
		auto *self = const_cast<LuaBridge *>(this);
		std::lock_guard<std::mutex> lock(self->statesM_);
		int n = 0;
		for (lua_State *L : self->states_)
			if (lua_gethookmask(L) != 0 && lua_gethook(L) != &agentClock) n++;
		return n;
	});
}

int64_t LuaBridge::startCodeHere(const std::string &code, const std::string &chunkName, const std::string &directory, std::string &error)
{
	if (luaL_loadbuffer(L_, code.data(), code.size(), ("@" + chunkName).c_str()) != LUA_OK)
	{
		error = lua_tostring(L_, -1) != nullptr ? lua_tostring(L_, -1) : tr("lua.unknown_error");
		lua_pop(L_, 1);
		return 0;
	}
	/* a coroutine of its own: where it yields, it waits for the next frame */
	lua_State *co = lua_newthread(L_);
	lua_insert(L_, -2);
	lua_xmove(L_, co, 1);
	if (agentSeconds_ > 0)
	{
		char seconds[32];
		std::snprintf(seconds, sizeof seconds, "%g", agentSeconds_);
		tAgentOutOfTime = tr("lua.agent_out_of_time", {seconds});
		tAgentDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int64_t>(agentSeconds_ * 1000));
		lua_sethook(co, agentClock, LUA_MASKCOUNT, kStopCheckEvery);
	}
	/* registered after any agent clock is set so armWhileAsked sees agentClock */
	knowState(co, true);
	Script s;
	s.id = nextId_++;
	s.directory = directory;
	s.thread = luaL_ref(L_, LUA_REGISTRYINDEX);
	s.co = co;
	scripts_.push_back(s);
	const int64_t id = s.id;
	const bool ok = resume(id, error);
	published();
	if (!ok)
	{
		stopHere(id, true);
		return 0;
	}
	const Script *now = find(id);
	if (now != nullptr && (now->stopAfter || (now->thread == LUA_NOREF && !keeps(id))))
		stopHere(id, now->everYielded || now->stopAfter);
	return id;
}

bool LuaBridge::resume(int64_t id, std::string &error)
{
	if (active_.count(id) != 0) return true;
	Script *s = find(id);
	if (s == nullptr || s->thread == LUA_NOREF) return true;
	lua_rawgeti(L_, LUA_REGISTRYINDEX, s->thread);
	lua_State *co = lua_tothread(L_, -1);
	const int64_t was = enterScript(id);
	const int64_t outer = resuming_;
	resuming_ = id;
	active_.insert(id);
	int results = 0;
	int status = LUA_ERRRUN;
	if (co != nullptr)
	{
		const Running running(*this);
		status = lua_resume(co, L_, 0, &results);
	}
	active_.erase(id);
	resuming_ = outer;
	enterScript(was);
	bool ok = true;
	/* what it waits for: emu.frameadvance yields "frame" */
	const bool frameWait = status == LUA_YIELD && results > 0 && lua_type(co, -results) == LUA_TSTRING &&
		std::string_view(lua_tostring(co, -results)) == "frame";
	if (status == LUA_YIELD || status == LUA_OK)
		lua_pop(co, results);
	else
	{
		error = co != nullptr && lua_tostring(co, -1) != nullptr ? lua_tostring(co, -1) : tr("lua.unknown_error");
		ok = false;
	}
	lua_pop(L_, 1);
	/* the script may have been let go while it ran (by its own call) */
	s = find(id);
	if (s != nullptr)
	{
		s->frameWait = frameWait;
		if (status == LUA_YIELD) s->everYielded = true;
	}
	if (s != nullptr && status != LUA_YIELD)
	{
		/* forgotten before it can be collected */
		knowState(s->co, false);
		s->co = nullptr;
		luaL_unref(L_, LUA_REGISTRYINDEX, s->thread);
		s->thread = LUA_NOREF;
	}
	return ok;
}

bool LuaBridge::keeps(int64_t id) { return askHere("__chimera_script_keeps", {Value(id)}) == "true"; }

void LuaBridge::published()
{
	/* what a script drew as it started is shown at once */
	callHook("__chimera_frame_end");
}

void LuaBridge::stop(int64_t id)
{
	/* asked before waiting: its code that runs and never waits stops at its next check */
	askStop(id);
	onScripts([&] {
		stopTaken(id);
		stopHere(id, true);
	});
}

void LuaBridge::stopHere(int64_t id, bool clearShapes)
{
	Script *s = find(id);
	if (s == nullptr) return;
	/* already being stopped (an OnExit function of its own asking again) */
	if (s->state == State::Stopped) return;
	if (resuming_ == id || active_.count(id) != 0)
	{
		/* its own code asked: it stops once that code waits or ends */
		s->stopAfter = true;
		return;
	}
	const bool dropShapes = clearShapes || s->everYielded;
	s->state = State::Stopped;
	/* its OnExit functions, then all it registered and its forms, as Chimera's */
	askHere("__chimera_script_stopped", {Value(id)});
	s = find(id);
	if (s == nullptr) return;
	knowState(s->co, false);
	if (s->thread != LUA_NOREF) luaL_unref(L_, LUA_REGISTRYINDEX, s->thread);
	scripts_.erase(scripts_.begin() + (s - scripts_.data()));
	/* the last one: what the scripts left with the libraries goes too */
	if (scripts_.empty()) callHook("__chimera_scripts_stopped");
	if (dropShapes)
	{
		/* drop any gui.* shapes queued by this script and reclaim Lua heap right away (issue 862) */
		askHere("__chimera_gui_clear_script", {Value(id)});
		lua_gc(L_, LUA_GCCOLLECT, 0);
	}
	if (onStopped) atWindow([&] { onStopped(id); });
}

void LuaBridge::setPaused(int64_t id, bool paused)
{
	onScripts([&] {
		if (Script *s = find(id)) s->state = paused ? State::Paused : State::Running;
	});
}

LuaBridge::State LuaBridge::state(int64_t id) const
{
	return onScripts([&] {
		for (const Script &s : scripts_)
			if (s.id == id) return s.state;
		return State::Stopped;
	});
}

void LuaBridge::stopAll()
{
	askStop(0, true);
	onScripts([&] {
		stopTaken(0, true);
		stopAllHere();
	});
}

void LuaBridge::stopAllHere()
{
	std::vector<int64_t> ids;
	for (const Script &s : scripts_) ids.push_back(s.id);
	for (const int64_t id : ids) stopHere(id, true);
	/* what the scripts left with the libraries goes with them (said again
	 * when there were none, or one's OnExit started another) */
	callHook("__chimera_scripts_stopped");
}

bool LuaBridge::running() const
{
	return onScripts([&] { return !scripts_.empty(); });
}

LuaBridge::Seen LuaBridge::seen()
{
	return onScripts([&] {
		Seen s;
		s.running = !scripts_.empty();
		for (const Script &script : scripts_) s.states[script.id] = script.state;
		s.stamp = askHere("__chimera_registered_stamp", {});
		return s;
	});
}

void LuaBridge::consoleClosed()
{
	askStop(0, true);
	onScripts([&] {
		stopTaken(0, true);
		callHook("__chimera_console_closed");
		stopAllHere();
	});
}

void LuaBridge::execute(const std::string &command)
{
	onScripts([&] { executeHere(command); });
}

void LuaBridge::executeHere(const std::string &command)
{
	if (command.find("emu.frameadvance(") != std::string::npos)
	{
		log("emu.frameadvance() can not be called from the console");
		return;
	}
	const int64_t was = enterScript(0);
	const int base = lua_gettop(L_);
	/* an expression's values; else a statement, as Chimera's console reads it */
	if (luaL_loadbuffer(L_, ("return " + command).data(), command.size() + 7, "=input") != LUA_OK)
	{
		lua_pop(L_, 1);
		if (luaL_loadbuffer(L_, command.data(), command.size(), "=input") != LUA_OK)
		{
			log(lua_tostring(L_, -1) != nullptr ? lua_tostring(L_, -1) : "unknown error");
			lua_settop(L_, base);
			enterScript(was);
			return;
		}
	}
	const uint64_t before = written_;
	const Running running(*this);
	if (lua_pcall(L_, 0, LUA_MULTRET, 0) != LUA_OK)
		log(lua_tostring(L_, -1) != nullptr ? lua_tostring(L_, -1) : "unknown error");
	else
	{
		/* what it gave back, printed as console.log prints it */
		const int n = lua_gettop(L_) - base;
		lua_pushboolean(L_, written_ != before);
		lua_setglobal(L_, "__chimera_console_printed");
		lua_getglobal(L_, "__chimera_console_result");
		if (lua_isfunction(L_, -1))
		{
			lua_insert(L_, base + 1);
			if (lua_pcall(L_, n, 0, 0) != LUA_OK) log(lua_tostring(L_, -1) != nullptr ? lua_tostring(L_, -1) : "?");
		}
	}
	lua_settop(L_, base);
	enterScript(was);
}

namespace {
/* the most tables within tables a value is followed into, as Chimera's */
constexpr int kLuaDepth = 8;

/* the value at `at` as JSON, as Chimera's run_lua says it */
json::Json luaValue(lua_State *L, int at, int depth)
{
	at = lua_absindex(L, at);
	switch (lua_type(L, at))
	{
	case LUA_TNIL:
		return {};
	case LUA_TBOOLEAN:
		return json::Json::boolean_(lua_toboolean(L, at) != 0);
	case LUA_TNUMBER:
	{
		if (lua_isinteger(L, at)) return json::Json::integer(static_cast<long long>(lua_tointeger(L, at)));
		const double d = lua_tonumber(L, at);
		/* a whole one is said as one */
		if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 9e15) return json::Json::integer(static_cast<long long>(d));
		if (!std::isfinite(d)) return json::Json::string(lua_tostring(L, at));
		return json::Json::number(d);
	}
	case LUA_TSTRING:
	{
		size_t n = 0;
		const char *s = lua_tolstring(L, at, &n);
		return json::Json::string(std::string(s, n));
	}
	case LUA_TFUNCTION:
		return json::Json::string("(a function)");
	case LUA_TTABLE:
	{
		if (depth >= kLuaDepth) return json::Json::string(tr("lua.too_deep"));
		/* every key, by its text: Lua keeps a table's keys in no order, and an answer should read the same each time */
		std::vector<std::pair<std::string, json::Json>> fields;
		std::vector<long long> whole;
		bool list = true;
		lua_pushnil(L);
		while (lua_next(L, at) != 0)
		{
			long long k = 0;
			if (lua_type(L, -2) == LUA_TNUMBER)
			{
				if (lua_isinteger(L, -2))
					k = static_cast<long long>(lua_tointeger(L, -2));
				else if (const double d = lua_tonumber(L, -2); d == std::floor(d) && std::fabs(d) < 9e15)
					k = static_cast<long long>(d);
			}
			if (k < 1) list = false;
			whole.push_back(k);
			std::string name;
			if (lua_type(L, -2) == LUA_TNUMBER || lua_type(L, -2) == LUA_TSTRING)
			{
				lua_pushvalue(L, -2);
				size_t n = 0;
				const char *s = lua_tolstring(L, -1, &n);
				name.assign(s, n);
				lua_pop(L, 1);
			}
			else if (lua_type(L, -2) == LUA_TBOOLEAN)
				name = lua_toboolean(L, -2) != 0 ? "true" : "false";
			else
				name = luaL_typename(L, -2);
			fields.emplace_back(std::move(name), luaValue(L, -1, depth + 1));
			lua_pop(L, 1);
		}
		json::Json out;
		if (list && !fields.empty())
		{
			std::vector<size_t> order(fields.size());
			for (size_t i = 0; i < order.size(); i++) order[i] = i;
			std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return whole[a] < whole[b]; });
			for (size_t i = 0; i < order.size() && list; i++) list = whole[order[i]] == static_cast<long long>(i + 1);
			if (list)
			{
				out.kind = json::Json::Kind::Array;
				for (size_t i : order) out.items.push_back(std::move(fields[i].second));
				return out;
			}
		}
		std::stable_sort(fields.begin(), fields.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
		out.kind = json::Json::Kind::Object;
		out.members = std::move(fields);
		return out;
	}
	default:
	{
		size_t n = 0;
		const char *s = luaL_tolstring(L, at, &n);
		json::Json out = json::Json::string(std::string(s, n));
		lua_pop(L, 1);
		return out;
	}
	}
}
} // namespace

int64_t LuaBridge::startForAgent(const std::string &code, const std::string &directory, std::string &error, double seconds)
{
	return onScripts([&]() -> int64_t {
		std::string level;
		while (code.find("]" + level + "]") != std::string::npos) level += '=';
		/* as run_lua's, but the code may wait for frames, and what it returns is kept for finishForAgent */
		const std::string chunk = "local code = [" + level + "[\n" + code + "\n]" + level + "]\n"
			"local run, failed = load('return ' .. code, '=input')\n"
			"if not run then run, failed = load(code, '=input') end\n"
			"if not run then error(failed, 0) end\n"
			"__chimera_agent_results = table.pack(run())\n";
		lua_pushnil(L_);
		lua_setglobal(L_, "__chimera_agent_results");
		agentSeconds_ = seconds;
		const int64_t id = startCodeHere(chunk, "run_lua", directory, error);
		agentSeconds_ = 0;
		return id;
	});
}

namespace {
/* English text sent to an MCP agent, as session_vm.cpp marks it (tools/check-texts.py) */
std::string forAgent(std::string text) { return text; }

std::string scriptEvalChunk(int64_t targetScript, const std::string &code, const char *resultVar)
{
	std::string level;
	while (code.find("]" + level + "]") != std::string::npos) level += '=';
	return "local code = [" + level + "[\n" + code + "\n]" + level + "]\n"
		"local _id=" + std::to_string(targetScript) + "\n"
		"local _out='" + std::string(resultVar) + "'\n"
		R"LUA(local env = __chimera_script_env(_id)
local run, failed = load('return ' .. code, '=input', 't', env)
if not run then run, failed = load(code, '=input', 't', env) end
if not run then error(failed, 0) end
_G[_out] = table.pack(run())
)LUA";
}
} // namespace

int64_t LuaBridge::startInScriptForAgent(int64_t targetScript, const std::string &code, std::string &error, double seconds)
{
	return onScripts([&]() -> int64_t {
		const Script *target = find(targetScript);
		if (target == nullptr)
		{
			error = forAgent("The script is no longer running.");
			return 0;
		}
		const std::string directory = target->directory;
		const std::string chunk = scriptEvalChunk(targetScript, code, "__chimera_agent_results");
		lua_pushnil(L_);
		lua_setglobal(L_, "__chimera_agent_results");
		agentSeconds_ = seconds;
		const int64_t id = startCodeHere(chunk, "run_lua", directory, error);
		agentSeconds_ = 0;
		return id;
	});
}

bool LuaBridge::runInScriptForAgent(int64_t targetScript, const std::string &code, std::string &results, std::string &error, double seconds)
{
	return onScripts([&] { return runInScriptForAgentHere(targetScript, code, results, error, seconds); });
}

bool LuaBridge::runInScriptForAgentHere(int64_t targetScript, const std::string &code, std::string &results, std::string &error, double seconds)
{
	const Script *target = find(targetScript);
	if (target == nullptr)
	{
		error = forAgent("The script is no longer running.");
		return false;
	}
	const std::string chunk = scriptEvalChunk(targetScript, code, "__chimera_run_results");
	if (luaL_loadbuffer(L_, chunk.data(), chunk.size(), "@run_lua") != LUA_OK)
	{
		error = lua_tostring(L_, -1) != nullptr ? lua_tostring(L_, -1) : tr("lua.unknown_error");
		lua_pop(L_, 1);
		return false;
	}
	lua_State *co = lua_newthread(L_);
	lua_insert(L_, -2);
	lua_xmove(L_, co, 1);
	const int ref = luaL_ref(L_, LUA_REGISTRYINDEX);
	if (seconds > 0)
	{
		char secs[32];
		std::snprintf(secs, sizeof secs, "%g", seconds);
		tAgentOutOfTime = tr("lua.agent_out_of_time", {secs});
		tAgentDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int64_t>(seconds * 1000));
		lua_sethook(co, agentClock, LUA_MASKCOUNT, kStopCheckEvery);
	}
	knowState(co, true);
	lua_pushnil(L_);
	lua_setglobal(L_, "__chimera_run_results");
	lua_pushboolean(L_, 1);
	lua_setglobal(L_, "__chimera_no_waits");
	const int64_t was = enterScript(targetScript);
	int nres = 0;
	int status = LUA_ERRRUN;
	{
		const Running running(*this);
		status = lua_resume(co, L_, 0, &nres);
	}
	enterScript(was);
	lua_pushnil(L_);
	lua_setglobal(L_, "__chimera_no_waits");
	if (status != LUA_OK && status != LUA_YIELD)
		error = lua_tostring(co, -1) != nullptr ? lua_tostring(co, -1) : tr("lua.unknown_error");
	if (status == LUA_OK || status == LUA_YIELD) lua_pop(co, nres);
	knowState(co, false);
	luaL_unref(L_, LUA_REGISTRYINDEX, ref);
	published();
	if (status == LUA_YIELD)
	{
		lua_pushnil(L_);
		lua_setglobal(L_, "__chimera_run_results");
		error = tr("lua.waited_for_frame");
		return false;
	}
	if (status != LUA_OK)
	{
		lua_pushnil(L_);
		lua_setglobal(L_, "__chimera_run_results");
		if (error.empty()) error = tr("lua.unknown_error");
		return false;
	}
	json::Json out;
	out.kind = json::Json::Kind::Array;
	const int base = lua_gettop(L_);
	lua_getglobal(L_, "__chimera_run_results");
	if (lua_istable(L_, -1))
	{
		lua_getfield(L_, -1, "n");
		const auto n = static_cast<int64_t>(lua_tointeger(L_, -1));
		lua_pop(L_, 1);
		for (int64_t i = 1; i <= n; i++)
		{
			lua_rawgeti(L_, -1, static_cast<lua_Integer>(i));
			out.items.push_back(luaValue(L_, -1, 0));
			lua_pop(L_, 1);
		}
	}
	lua_settop(L_, base);
	lua_pushnil(L_);
	lua_setglobal(L_, "__chimera_run_results");
	/* flush any gui.* drawings made by the inspected script call while paused */
	callHook("__chimera_frame_end");
	results = json::write(out);
	return true;
}

void LuaBridge::finishForAgent(int64_t id, bool &ended, std::string &results, std::string &error)
{
	onScripts([&] {
		/* still waiting for a frame after the frames played: stopped */
		const Script *s = find(id);
		ended = s == nullptr || s->thread == LUA_NOREF;
		if (s != nullptr) stopHere(id);
		if (const auto failed = agentFailed_.find(id); failed != agentFailed_.end())
		{
			error = failed->second;
			agentFailed_.erase(failed);
		}
		json::Json out;
		out.kind = json::Json::Kind::Array;
		const int base = lua_gettop(L_);
		lua_getglobal(L_, "__chimera_agent_results");
		if (lua_istable(L_, -1))
		{
			lua_getfield(L_, -1, "n");
			const auto n = static_cast<int64_t>(lua_tointeger(L_, -1));
			lua_pop(L_, 1);
			for (int64_t i = 1; i <= n; i++)
			{
				lua_rawgeti(L_, -1, static_cast<lua_Integer>(i));
				out.items.push_back(luaValue(L_, -1, 0));
				lua_pop(L_, 1);
			}
		}
		lua_settop(L_, base);
		lua_pushnil(L_);
		lua_setglobal(L_, "__chimera_agent_results");
		results = json::write(out);
		return 0;
	});
}

bool LuaBridge::runForAgent(const std::string &code, const std::string &directory, std::string &results, std::string &error, double seconds)
{
	return onScripts([&] { return runForAgentHere(code, directory, results, error, seconds); });
}

bool LuaBridge::runForAgentHere(const std::string &code, const std::string &directory, std::string &results, std::string &error, double seconds)
{
	/* the code as a Lua long string, whose brackets it does not contain; whether it is
	 * an expression is asked of Lua's own load, as Chimera asks */
	std::string level;
	while (code.find("]" + level + "]") != std::string::npos) level += '=';
	/* a line end before the closing brackets: code ending in ']' would close them early */
	const std::string chunk = "local code = [" + level + "[\n" + code + "\n]" + level + "]\n"
		"local run, failed = load('return ' .. code, '=input')\n"
		"if not run then run, failed = load(code, '=input') end\n"
		"if not run then error(failed, 0) end\n"
		"__chimera_run_results = table.pack(run())\n";
	lua_pushboolean(L_, 1);
	lua_setglobal(L_, "__chimera_no_waits");
	agentSeconds_ = seconds;
	const int64_t id = startCodeHere(chunk, "run_lua", directory, error);
	agentSeconds_ = 0;
	lua_pushnil(L_);
	lua_setglobal(L_, "__chimera_no_waits");
	/* waited all the same (coroutine.yield): nothing would go on with it */
	if (const Script *s = id != 0 ? find(id) : nullptr; s != nullptr && s->thread != LUA_NOREF)
	{
		stopHere(id);
		lua_pushnil(L_);
		lua_setglobal(L_, "__chimera_run_results");
		error = tr("lua.waited_for_frame");
		return false;
	}
	json::Json out;
	out.kind = json::Json::Kind::Array;
	const int base = lua_gettop(L_);
	lua_getglobal(L_, "__chimera_run_results");
	if (id != 0 && lua_istable(L_, -1))
	{
		lua_getfield(L_, -1, "n");
		const auto n = static_cast<int64_t>(lua_tointeger(L_, -1));
		lua_pop(L_, 1);
		for (int64_t i = 1; i <= n; i++)
		{
			lua_rawgeti(L_, -1, static_cast<lua_Integer>(i));
			out.items.push_back(luaValue(L_, -1, 0));
			lua_pop(L_, 1);
		}
	}
	lua_settop(L_, base);
	lua_pushnil(L_);
	lua_setglobal(L_, "__chimera_run_results");
	if (id == 0)
	{
		if (error.empty()) error = tr("lua.unknown_error");
		return false;
	}
	results = json::write(out);
	return true;
}

void LuaBridge::callHook(const char *name)
{
	lua_getglobal(L_, name);
	if (lua_isfunction(L_, -1))
	{
		const Running running(*this);
		if (lua_pcall(L_, 0, 0, 0) != LUA_OK)
		{
			log(std::string(name) + ": " + (lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "?"));
			lua_pop(L_, 1);
		}
	}
	else
		lua_pop(L_, 1);
}

void LuaBridge::callHook(const char *name, int64_t arg)
{
	onScripts([&] { askHere(name, {Value(arg)}); });
}

void LuaBridge::notify(const char *name, int64_t arg)
{
	if (!toScriptsLater)
	{
		callHook(name, arg);
		return;
	}
	toScriptsLater([this, name, arg] { askHere(name, {Value(arg)}); });
}

std::string LuaBridge::ask(const char *name, const std::vector<Value> &args)
{
	return onScripts([&] { return askHere(name, args); });
}

std::string LuaBridge::askHere(const char *name, const std::vector<Value> &args)
{
	lua_getglobal(L_, name);
	if (!lua_isfunction(L_, -1))
	{
		lua_pop(L_, 1);
		return {};
	}
	for (const Value &v : args) push(L_, v);
	const Running running(*this);
	if (lua_pcall(L_, static_cast<int>(args.size()), 1, 0) != LUA_OK)
	{
		log(std::string(name) + ": " + (lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "?"));
		lua_pop(L_, 1);
		return {};
	}
	std::string out;
	if (lua_type(L_, -1) == LUA_TSTRING || lua_type(L_, -1) == LUA_TNUMBER)
	{
		size_t n = 0;
		const char *s = lua_tolstring(L_, -1, &n);
		out.assign(s, n);
	}
	else if (lua_type(L_, -1) == LUA_TBOOLEAN && lua_toboolean(L_, -1))
		out = "true";
	lua_pop(L_, 1);
	return out;
}

std::string LuaBridge::query(const char *name, int64_t row, const std::string &column)
{
	return onScripts([&] { return askHere(name, {Value(row), Value(column)}); });
}

void LuaBridge::query(std::vector<Cell> &cells)
{
	static const char *const hooks[] = {"__chimera_query_bg", "__chimera_query_text", "__chimera_query_icon"};
	onScripts([&] {
		/* the kinds some script answers: b its colour, t its text, i its icon */
		const std::string kinds = askHere("__chimera_query_kinds", {});
		for (Cell &cell : cells)
		{
			const int kind = std::clamp(cell.kind, 0, 2);
			cell.answer = kinds.find("bti"[kind]) == std::string::npos ? std::string() : askHere(hooks[kind], {Value(cell.row), Value(cell.column)});
		}
	});
}

void LuaBridge::frameStart()
{
	onScripts([&] {
		/* the libraries' frame: what the gui drew last frame goes, and what is drawn now is shown at its end */
		callHook("__chimera_frame_begin");
		begun_ = true;
		callHook("__chimera_frame_start_events");
	});
}

void LuaBridge::frameDone()
{
	onScripts([&] { frameDoneHere(); });
}

void LuaBridge::frameDoneHere()
{
	/* the machine moved without a frame of its own (or the caller has no
	 * before): the frame's start too, as it always was */
	if (!begun_)
	{
		callHook("__chimera_frame_begin");
		callHook("__chimera_frame_start_events");
	}
	begun_ = false;
	callHook("__chimera_frame_end_events");
	resumeRunning(true);
	callHook("__chimera_frame_end");
}

void LuaBridge::inputPoll()
{
	onScripts([&] { callHook("__chimera_input_poll_events"); });
}

std::optional<uint64_t> LuaBridge::memoryAccess(int32_t kind, int32_t scope, uint64_t address, uint64_t value, int32_t size, bool replaceable)
{
	const std::string now = onScripts([&] {
		return askHere("__chimera_memory_events", {Value(int64_t{kind}), Value(int64_t{scope}), Value(static_cast<int64_t>(address)),
													  Value(static_cast<int64_t>(value)), Value(int64_t{size}), Value(replaceable)});
	});
	/* a whole number, as Lua's 64 bits; "" when no function gave one */
	if (now.empty()) return std::nullopt;
	char *end = nullptr;
	const long long n = std::strtoll(now.c_str(), &end, 10);
	if (end == now.c_str() || *end != 0) return std::nullopt;
	return static_cast<uint64_t>(n);
}

std::string LuaBridge::userdataText()
{
	return ask("__chimera_userdata_text", {});
}

void LuaBridge::branchLoaded(const std::optional<std::string> &userdata, const std::string &name)
{
	onScripts([&] { askHere("__chimera_branch_state_loaded", {userdata ? Value(*userdata) : Value(), Value(name)}); });
}

bool LuaBridge::yieldTurn()
{
	return onScripts([&] {
		bool any = false;
		const bool stopped = resumeRunning(false, &any);
		/* push updated gui.* shapes drawn while paused; short-circuits when unchanged (issue 862) */
		if (any) callHook("__chimera_frame_end");
		return stopped;
	});
}

bool LuaBridge::resumeRunning(bool frames, bool *ran)
{
	/* the running scripts go on, each to its next wait (a list taken first:
	 * one that starts or stops another does not change it under this loop) */
	std::vector<int64_t> ids;
	for (const Script &s : scripts_)
		if (s.state == State::Running && (frames || (s.thread != LUA_NOREF && !s.frameWait))) ids.push_back(s.id);
	bool stopped = false;
	for (const int64_t id : ids)
	{
		if (active_.count(id) != 0) continue;
		const Script *s = find(id);
		if (s == nullptr || s->state != State::Running) continue;
		if (ran != nullptr) *ran = true;
		/* while paused, arm lazy clearing of this script's previous emu.yield() shapes
		 * on its first draw in this pass so repeated draws replace rather than leak (issue 862) */
		if (!frames) askHere("__chimera_yield_begin", {Value(id)});
		std::string error;
		if (!resume(id, error))
		{
			log("script stopped: " + error);
			agentFailed_[id] = error;
			if (onFailed) atWindow([&] { onFailed(id, error); });
			stopHere(id, true);
			stopped = true;
			continue;
		}
		s = find(id);
		if (s != nullptr && (s->stopAfter || (s->thread == LUA_NOREF && !keeps(id))))
		{
			stopHere(id, true);
			stopped = true;
		}
	}
	return stopped;
}

std::string LuaBridge::describe() const
{
	std::string out = "[";
	for (size_t m = 0; m < models_.size(); m++)
	{
		const ViewModel &vm = *models_[m];
		out += m ? ",\n" : "\n";
		out += " {\"name\": " + quoted(vm.name()) + ", \"properties\": [";
		for (size_t i = 0; i < vm.properties().size(); i++)
		{
			const auto &p = vm.properties()[i];
			out += (i ? ", " : "") + std::string("{\"name\": ") + quoted(p.name) + ", \"help\": " + quoted(p.help) +
				", \"settable\": " + (p.set ? "true" : "false") + "}";
		}
		out += "], \"commands\": [";
		for (size_t i = 0; i < vm.commands().size(); i++)
		{
			const auto &c = vm.commands()[i];
			out += (i ? ", " : "") + std::string("{\"name\": ") + quoted(c.name) + ", \"help\": " + quoted(c.help) + ", \"params\": [";
			for (size_t k = 0; k < c.params.size(); k++) out += (k ? ", " : "") + quoted(c.params[k]);
			out += "]}";
		}
		out += "]}";
	}
	return out + "\n]\n";
}

} // namespace chimera::vm
