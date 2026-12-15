/* The contract between Chimera and the core packages it is given, checked
 * against real packages.
 *
 * Chimera ships no cores: each core publishes its own package, so a change to
 * Chimera could break every core at once, and a core could publish a package
 * Chimera misreads, with nothing in either build to say so. CI fills a folder
 * with packages (each core's own, or every core's newest published one) and
 * this reads them: no game, no firmware, no emulation. Whether the emulation
 * is right is each core's own tests'.
 *
 *   test-packages [<folder>]    the folder, else CHIMERA_CORES_DIR, else build/Cores
 *   test-packages --self        the rules alone, on packages made up here
 *
 * Prints PASS or FAIL for each check and what failed; exits 1 when one
 * failed, and 77 (a skip, to a test runner) when the folder holds no package:
 * a check that passes with nothing to check is worse than none. */
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include "chimera/engine.h"
#include "chimera/vm/cores_vm.hpp"
#include "chimera/vm/json.hpp"
#include "chimera/vm/settings_form.hpp"

using chimera::vm::CoresViewModel;
using chimera::vm::SettingsForm;
using chimera::vm::json::Json;
namespace fs = std::filesystem;

namespace {

/* the key names the window sends, by every system's table (key_names.cpp) */
struct KeyCode
{
	uint32_t code;
	const char *name;
};
#include "../../qt/key_codes.inc"

int failedChecks = 0;

void report(const char *check, const std::vector<std::string> &wrong)
{
	if (wrong.empty())
	{
		std::printf("PASS  %s\n", check);
		return;
	}
	failedChecks++;
	std::printf("FAIL  %s (%zu)\n", check, wrong.size());
	for (size_t i = 0; i < wrong.size() && i < 40; i++) std::printf("        %s\n", wrong[i].c_str());
}

std::string lower(std::string s)
{
	for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

std::vector<std::string> split(const std::string &text, const char *seps)
{
	std::vector<std::string> parts;
	std::string part;
	auto flush = [&] {
		const size_t a = part.find_first_not_of(" \t"), b = part.find_last_not_of(" \t");
		parts.push_back(a == std::string::npos ? std::string() : part.substr(a, b - a + 1));
		part.clear();
	};
	for (char c : text)
	{
		if (std::strchr(seps, c) != nullptr) flush();
		else part += c;
	}
	flush();
	return parts;
}

/* a package, as read from its file */
struct Package
{
	std::string path, name; /* name: the file's, without .chimeraCore */
	std::string error;      /* why it could not be read, "" when it could */
	bool waterbox = false;
	Json cfg, keybinds;
	bool hasKeybinds = false;
	std::map<std::string, std::string> entries; /* what was asked of it, by name */
	std::string languageProblems;               /* ce_package_language_problems: "" when none */
	std::string functionProblems;               /* ce_function_declaration_problems: "" when none */
};

/* a text's lines, each without its line end */
std::vector<std::string> lines(const std::string &text)
{
	std::vector<std::string> out;
	std::string line;
	for (const char c : text)
	{
		if (c != '\n')
		{
			line += c;
			continue;
		}
		out.push_back(line);
		line.clear();
	}
	if (!line.empty()) out.push_back(line);
	return out;
}

std::string entryText(ce_package *p, const char *name)
{
	uint64_t len = 0;
	const uint8_t *d = ce_package_entry(p, name, &len);
	return d == nullptr ? std::string() : std::string(reinterpret_cast<const char *>(d), static_cast<size_t>(len));
}

Package readPackage(const std::string &path)
{
	Package k;
	k.path = path;
	k.name = fs::path(path).stem().string();
	const char *perr = nullptr;
	ce_package *p = ce_package_open(path.c_str(), &perr);
	if (p == nullptr)
	{
		k.error = std::string("not a core package: ") + (perr != nullptr ? perr : "it does not open");
		return k;
	}
	k.waterbox = ce_package_is_waterbox(p) != 0;
	k.languageProblems = ce_package_language_problems(p);
	if (!k.waterbox) k.error = "no core.wbx and waterbox.config at its top level";
	std::string jerr;
	const std::string config = entryText(p, "waterbox.config");
	if (k.waterbox && !chimera::vm::json::parse(config, k.cfg, jerr))
		k.error = "waterbox.config does not read: " + jerr;
	k.functionProblems = ce_function_declaration_problems(config.data(), config.size());
	const std::string binds = entryText(p, "default_keybinds.json");
	if (!binds.empty())
	{
		if (chimera::vm::json::parse(binds, k.keybinds, jerr)) k.hasKeybinds = true;
		else if (k.error.empty()) k.error = "default_keybinds.json does not read: " + jerr;
	}
	/* the controller's pictures and the licence list, for the picture check */
	auto keep = [&](const Json *input) {
		if (input == nullptr) return;
		if (const Json *pic = input->find("picture"); pic != nullptr && !pic->text.empty())
			if (ce_package_has_entry(p, pic->text.c_str())) k.entries[pic->text] = entryText(p, pic->text.c_str());
	};
	keep(k.cfg.find("input"));
	if (const Json *machines = k.cfg.find("machines"))
		for (const Json &m : machines->items) keep(m.find("input"));
	k.entries["licenses/licenses.json"] = entryText(p, "licenses/licenses.json");
	/* the core's own windows' files (issue 610), by name: whether each is there */
	if (const Json *windows = k.cfg.find("windows"))
		for (const Json &w : windows->items)
			if (const Json *qml = w.find("qml"); qml != nullptr && !qml->text.empty() && ce_package_has_entry(p, qml->text.c_str()))
				k.entries[qml->text] = "there";
	ce_package_free(p);
	return k;
}

/* the machines a package names: its systemId, or its machines' */
std::vector<std::string> systemIds(const Json &cfg)
{
	std::vector<std::string> ids;
	if (const Json *machines = cfg.find("machines"); machines != nullptr && !machines->items.empty())
	{
		for (const Json &m : machines->items)
			if (const Json *id = m.find("systemId"); id != nullptr && !id->text.empty()) ids.push_back(id->text);
			else if (const Json *mid = m.find("id"); mid != nullptr && !mid->text.empty()) ids.push_back(mid->text);
	}
	if (ids.empty())
		if (const Json *id = cfg.find("systemId"); id != nullptr && !id->text.empty()) ids.push_back(id->text);
	return ids;
}

/* the controllers a package declares: its own input and each machine's */
std::vector<const Json *> inputsOf(const Json &cfg)
{
	std::vector<const Json *> out;
	if (const Json *i = cfg.find("input")) out.push_back(i);
	if (const Json *machines = cfg.find("machines"))
		for (const Json &m : machines->items)
			if (const Json *i = m.find("input")) out.push_back(i);
	return out;
}

std::vector<std::string> buttonsOf(const Json &cfg)
{
	std::vector<std::string> out;
	for (const Json *i : inputsOf(cfg))
		if (const Json *b = i->find("buttons"))
			for (const Json &n : b->items) out.push_back(n.text);
	return out;
}

std::vector<std::string> axesOf(const Json &cfg)
{
	std::vector<std::string> out;
	for (const Json *i : inputsOf(cfg))
		if (const Json *a = i->find("axes"))
			for (const Json &n : a->items)
				if (const Json *name = n.find("name")) out.push_back(name->text);
	return out;
}

/* ---- the settings rules, as the window reads a package ---- */

/* a package with no machines is one machine, and narrows nothing; a machine
 * takes the declarations with no "when" and those whose "when" names it: one
 * of its own "when" values, or its id when it has no "when" (the engine's
 * rule, docs/project.md). A machine needs no "when" list */
std::vector<const Json *> settingsFor(const Json &cfg, const Json *machine)
{
	std::vector<const Json *> out;
	const Json *settings = cfg.find("settings");
	if (settings == nullptr) return out;
	std::vector<std::string> scopes;
	if (machine != nullptr)
	{
		if (const Json *when = machine->find("when"); when != nullptr && when->kind == Json::Kind::Array)
		{
			for (const Json &w : when->items)
				if (w.kind == Json::Kind::String) scopes.push_back(w.text);
		}
		else if (const Json *id = machine->find("id"); id != nullptr && id->kind == Json::Kind::String)
			scopes.push_back(id->text);
	}
	/* as the engine reads a declaration's "when": only an array narrows, an
	 * empty one names no machine, and an item that is not a string names none */
	for (const Json &d : settings->items)
	{
		const Json *when = d.find("when");
		if (scopes.empty() || when == nullptr || when->kind != Json::Kind::Array)
		{
			out.push_back(&d);
			continue;
		}
		for (const Json &w : when->items)
			if (w.kind == Json::Kind::String && std::find(scopes.begin(), scopes.end(), w.text) != scopes.end())
			{
				out.push_back(&d);
				break;
			}
	}
	return out;
}

std::vector<const Json *> machinesOf(const Json &cfg)
{
	std::vector<const Json *> out;
	if (const Json *machines = cfg.find("machines"); machines != nullptr && !machines->items.empty())
		for (const Json &m : machines->items) out.push_back(&m);
	else
		out.push_back(nullptr);
	return out;
}

std::string nameOf(const Json &decl)
{
	const Json *n = decl.find("name");
	return n != nullptr ? n->text : std::string();
}

std::vector<std::string> settingsDeclaredTwice(const Json &cfg)
{
	std::vector<std::string> out;
	for (const Json *machine : machinesOf(cfg))
	{
		std::map<std::string, int> count;
		std::vector<std::string> order;
		for (const Json *d : settingsFor(cfg, machine))
			if (count[nameOf(*d)]++ == 0) order.push_back(nameOf(*d));
		std::string where = "its one machine";
		if (machine != nullptr)
			if (const Json *id = machine->find("id")) where = id->text;
		for (const std::string &n : order)
			if (count[n] > 1) out.push_back("'" + n + "' has " + std::to_string(count[n]) + " declarations on " + where);
	}
	return out;
}

std::vector<std::string> soundRatesOutOfRange(const Json &cfg)
{
	auto real = [](double r) { return r >= 8000 && r <= 192000; };
	std::vector<std::string> out;
	if (const Json *audio = cfg.find("audio"))
		if (const Json *rate = audio->find("rate"); rate != nullptr && !real(rate->number()))
			out.push_back("audio.rate is " + rate->text);
	if (const Json *machines = cfg.find("machines"))
		for (const Json &m : machines->items)
			if (const Json *rate = m.find("audioRate"); rate != nullptr && !real(rate->number()))
				out.push_back("machine " + (m.find("id") != nullptr ? m.find("id")->text : std::string("?")) + ": audioRate is " + rate->text);
	return out;
}

std::vector<std::string> labelsOfNoValue(const Json &cfg)
{
	std::vector<std::string> out;
	if (const Json *settings = cfg.find("settings"))
		for (const Json &d : settings->items)
			if (const Json *labels = d.find("optionLabels"))
				for (const auto &[value, label] : labels->members)
				{
					bool found = false;
					if (const Json *options = d.find("options"))
						for (const Json &o : options->items) found = found || o.text == value;
					if (!found) out.push_back("'" + nameOf(d) + "' labels '" + value + "', which is not one of its values");
				}
	return out;
}

/* A core's tool finds each file it reads or writes under its name, beside two
 * that Chimera gives every tool run: the request ("tool") and the settings
 * ("settings"). A file of the tool's with one of those names could not be
 * given to it (user-decided, 2026-11-02; docs/project.md). */
std::vector<std::string> toolFilesNamedAsChimeras(const Json &cfg)
{
	static const std::set<std::string> taken = {"tool", "settings"};
	std::vector<std::string> out;
	if (const Json *tools = cfg.find("tools"))
		for (const Json &t : tools->items)
		{
			const Json *id = t.find("id");
			for (const char *list : {"inputs", "outputs"})
				if (const Json *files = t.find(list))
					for (const Json &f : files->items)
						if (const Json *name = f.find("name"); name != nullptr && taken.count(name->text))
							out.push_back("tool '" + (id != nullptr ? id->text : std::string("?")) + "' names a file '" + name->text
								+ "', the name of a file Chimera gives every tool");
		}
	return out;
}

/* A core's own windows (issue 610): each has an id of its own, and its
 * design is a .qml file of the package under windows/, the folder Chimera
 * unpacks for its engine and lets it load from (docs/porting-a-core.md) */
std::vector<std::string> windowProblems(const Json &cfg, const std::function<bool(const std::string &)> &there)
{
	std::vector<std::string> out;
	std::set<std::string> ids;
	if (const Json *windows = cfg.find("windows"))
		for (const Json &w : windows->items)
		{
			const Json *id = w.find("id"), *qml = w.find("qml"), *menu = w.find("menu");
			const std::string name = id != nullptr ? id->text : std::string();
			if (name.empty()) out.push_back("a window has no id");
			else if (!ids.insert(name).second) out.push_back("window '" + name + "' is declared twice");
			if (menu == nullptr || menu->text.empty()) out.push_back("window '" + name + "' has no menu item");
			const std::string file = qml != nullptr ? qml->text : std::string();
			if (file.rfind("windows/", 0) != 0 || file.size() < 13 || file.compare(file.size() - 4, 4, ".qml") != 0)
				out.push_back("window '" + name + "' is drawn by '" + file + "', which is no .qml file under windows/");
			else if (!there(file))
				out.push_back("window '" + name + "' is drawn by '" + file + "', which the package does not have");
		}
	return out;
}

std::vector<std::string> unknownSettingTypes(const Json &cfg)
{
	static const std::set<std::string> known = {"bool", "int", "uint", "long", "ulong", "float", "string", "enum", "datetime"};
	std::vector<std::string> out;
	if (const Json *settings = cfg.find("settings"))
		for (const Json &d : settings->items)
			if (!known.count(lower(SettingsForm::typeOf(d))))
			{
				const Json *t = d.find("type");
				const std::string line = "'" + nameOf(d) + "' is of type '" + (t != nullptr ? t->text : SettingsForm::typeOf(d)) + "', which Chimera does not know";
				if (std::find(out.begin(), out.end(), line) == out.end()) out.push_back(line);
			}
	return out;
}

/* the kind of OpenGL context a core asks of the GPU bridge (video.glProfile,
 * user-decided 2026-12-08): absent, "core" or "compatibility" */
std::vector<std::string> glProfileProblems(const Json &cfg)
{
	const Json *video = cfg.find("video");
	const Json *profile = video != nullptr ? video->find("glProfile") : nullptr;
	if (profile == nullptr) return {};
	if (profile->kind == Json::Kind::String && (profile->text == "core" || profile->text == "compatibility")) return {};
	return {"video.glProfile is '" + profile->text + "', which is neither 'core' nor 'compatibility'"};
}

/* where a package runs: "runsOn" lists at least one of the six, and
 * nothing else (2026-11-05). Which of them its own CPU is, publish-core.sh
 * checks against its core.wbx. */
std::vector<std::string> runsOnProblems(const Json &cfg)
{
	static const std::set<std::string> known = {"windows-x86_64", "windows-aarch64", "linux-x86_64", "linux-aarch64",
		"macos-x86_64", "macos-aarch64"};
	const Json *runsOn = cfg.find("runsOn");
	if (runsOn == nullptr || runsOn->kind != Json::Kind::Array || runsOn->items.empty())
		return {"it does not say where it runs ('runsOn')"};
	std::vector<std::string> out;
	for (const Json &e : runsOn->items)
		if (e.kind != Json::Kind::String || !known.count(e.text))
			out.push_back("'runsOn' lists '" + e.text + "', which is not one of the six");
	return out;
}

/* A firmware entry's known dumps and "acceptAny" (user-decided, 2026-12-04):
 * an item of "sha1s" is a hash or {"sha1", "label"}; every hash an entry
 * names is 40 hex digits and named once; an entry that takes any file says
 * so with true or false, and declares its size and at least one known dump,
 * since a file of another size is refused and the known ones are how its
 * files are found. */
std::vector<std::string> firmwareProblems(const Json &cfg)
{
	std::vector<std::string> out;
	const Json *list = cfg.find("firmware");
	if (list == nullptr || list->kind != Json::Kind::Array) return out;
	static const std::regex sha1(R"(^[0-9A-Fa-f]{40}$)");
	for (const Json &e : list->items)
	{
		const Json *idText = e.find("id");
		const std::string id = "'" + (idText != nullptr ? idText->text : std::string()) + "'";
		std::vector<std::string> hashes;
		bool checkFirst = false;
		if (const Json *any = e.find("acceptAny"))
		{
			if (any->kind != Json::Kind::Bool) out.push_back(id + ": acceptAny is neither true nor false");
			else if (any->boolean)
			{
				checkFirst = true;
				const Json *size = e.find("size");
				if (size == nullptr || size->number() <= 0) out.push_back(id + " takes any file but declares no size");
			}
		}
		const Json *first = e.find("sha1");
		if (first != nullptr && first->kind == Json::Kind::String && !first->text.empty()) hashes.push_back(first->text);
		if (const Json *others = e.find("sha1s"))
		{
			checkFirst = checkFirst || (others->kind == Json::Kind::Array && !others->items.empty());
			if (others->kind != Json::Kind::Array) out.push_back(id + ": sha1s is not a list");
			else
				for (size_t i = 0; i < others->items.size(); i++)
				{
					const Json &h = others->items[i];
					const Json *hash = h.kind == Json::Kind::Object ? h.find("sha1") : nullptr;
					const Json *label = h.kind == Json::Kind::Object ? h.find("label") : nullptr;
					if (h.kind == Json::Kind::String) hashes.push_back(h.text);
					else if (hash != nullptr && hash->kind == Json::Kind::String && label != nullptr && label->kind == Json::Kind::String &&
							 !label->text.empty())
						hashes.push_back(hash->text);
					else
						out.push_back(id + ": sha1s[" + std::to_string(i) + "] is neither a hash nor {\"sha1\", \"label\"}");
				}
		}
		const Json *any = e.find("acceptAny");
		if (any != nullptr && any->kind == Json::Kind::Bool && any->boolean && hashes.empty())
			out.push_back(id + " takes any file but names no known dump");
		/* the hashes of an entry that says acceptAny or lists other dumps;
		 * an entry with neither is read as it always was */
		if (!checkFirst) continue;
		std::set<std::string> seen;
		for (const std::string &h : hashes)
		{
			if (!std::regex_match(h, sha1)) out.push_back(id + ": '" + h + "' is not a SHA-1 (40 hex digits)");
			if (!seen.insert(lower(h)).second) out.push_back(id + " names " + h + " twice");
		}
	}
	return out;
}

/* ---- the input names the window sends ---- */

const std::set<std::string> controllerButtons = {"A", "B", "X", "Y", "Back", "Guide", "Start", "LeftThumb", "RightThumb",
	"LeftShoulder", "RightShoulder", "DpadUp", "DpadDown", "DpadLeft", "DpadRight", "Misc", "Paddle1", "Paddle2", "Paddle3",
	"Paddle4", "Touchpad", "LStickUp", "LStickDown", "LStickLeft", "LStickRight", "RStickUp", "RStickDown", "RStickLeft",
	"RStickRight", "LeftTrigger", "RightTrigger"};
const std::set<std::string> controllerAxes = {"LeftThumbX", "LeftThumbY", "RightThumbX", "RightThumbY", "LeftTrigger",
	"RightTrigger", "TouchpadX", "TouchpadY"};
const std::regex joystickButton(R"(^([XYZWVSQPN][+-]|Axis\d+[+-]|B\d+|POV\d+[UDLR])$)");
const std::regex joystickAxis(R"(^([XYZWVSQPN]|Axis\d+) Axis$)");
const std::regex gamepadPart(R"(^([XJ])\d+ (.+)$)");
const std::set<std::string> mouseAxes = {"WMouse X", "WMouse Y", "RMouse X", "RMouse Y"};

std::set<std::string> keyAndMouseButtons()
{
	std::set<std::string> names = {"Shift", "Ctrl", "Alt", "WMouse L", "WMouse M", "WMouse R", "WMouse 1", "WMouse 2",
		"WMouse WheelUp", "WMouse WheelDown"};
	for (const KeyCode &k : windowsKeys) names.insert(k.name);
	for (const KeyCode &k : windowsLayoutKeys) names.insert(k.name);
	for (const KeyCode &k : linuxKeys) names.insert(k.name);
	for (const KeyCode &k : macKeys) names.insert(k.name);
	return names;
}

/* ---- the packages ---- */

std::vector<Package> packagesIn(const std::string &folder)
{
	std::vector<Package> out;
	std::error_code ec;
	std::vector<std::string> paths;
	for (const auto &e : fs::directory_iterator(folder, ec))
		if (e.path().extension() == ".chimeraCore") paths.push_back(e.path().string());
	std::sort(paths.begin(), paths.end());
	for (const std::string &p : paths) out.push_back(readPackage(p));
	return out;
}

/* each core's newest: an older version kept for old projects is what it was */
std::vector<const Package *> newest(const std::vector<Package> &all)
{
	std::map<std::string, const Package *> best;
	const std::regex suffix("-[0-9a-f]{7,40}$", std::regex::icase);
	for (const Package &k : all)
	{
		if (!k.error.empty()) continue;
		const std::string core = lower(std::regex_replace(k.name, suffix, ""));
		const Json *d = k.cfg.find("versionDate");
		const std::string date = d != nullptr ? d->text : std::string();
		auto it = best.find(core);
		std::error_code ec;
		if (it == best.end()) best[core] = &k;
		else
		{
			const Json *od = it->second->cfg.find("versionDate");
			const std::string odate = od != nullptr ? od->text : std::string();
			if (date > odate || (date == odate && fs::last_write_time(k.path, ec) > fs::last_write_time(it->second->path, ec))) it->second = &k;
		}
	}
	std::vector<const Package *> out;
	for (const auto &[core, k] : best) out.push_back(k);
	return out;
}

void checkPackages(const std::vector<Package> &all)
{
	const std::vector<const Package *> fresh = newest(all);
	std::vector<const Package *> readable;
	for (const Package &k : all)
		if (k.error.empty()) readable.push_back(&k);

	{
		std::vector<std::string> wrong;
		for (const Package &k : all)
			if (!k.error.empty()) wrong.push_back(k.name + ": " + k.error);
		report("every package is readable", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Package *k : readable)
			if (const std::string why = CoresViewModel::abiRefusal(k->cfg); !why.empty()) wrong.push_back(k->name + ": " + why);
		report("every package is built for a guest ABI this Chimera runs", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Package *k : readable)
			for (const std::string &w : runsOnProblems(k->cfg)) wrong.push_back(k->name + ": " + w);
		report("every package says where it runs", wrong);
	}
	{
		/* the package's texts are keys of its own language tables, one for
		 * every language Chimera has, every key in each (docs/translations.md) */
		std::vector<std::string> wrong;
		for (const Package *k : readable)
		{
			std::string line;
			for (const char c : k->languageProblems)
			{
				if (c != '\n') { line += c; continue; }
				wrong.push_back(k->name + ": " + line);
				line.clear();
			}
		}
		report("every package's texts are in every language Chimera has", wrong);
	}
	{
		/* what the window takes from a package: its core's name, its machines,
		 * and its settings, read as New Project and Project Settings read them */
		std::vector<std::string> wrong;
		for (const Package *k : readable)
		{
			const Json *core = k->cfg.find("coreName");
			if (core == nullptr || core->text.empty()) wrong.push_back(k->name + ": names no core");
			if (systemIds(k->cfg).empty()) wrong.push_back(k->name + ": claims no machine");
			std::vector<Json> decl;
			if (const Json *s = k->cfg.find("settings")) decl = s->items;
			std::vector<Json> machines;
			if (const Json *m = k->cfg.find("machines")) machines = m->items;
			const Json *chooser = k->cfg.find("machineSetting");
			SettingsForm form;
			form.declare(decl, chooser != nullptr ? chooser->text : std::string());
			form.declareMachines(machines);
			form.setSlots("{}");
		form.setValues(Json());
			form.evaluate();
			for (const Json &d : decl)
				if (nameOf(d).empty()) wrong.push_back(k->name + ": a setting with no name");
		}
		report("every package is one the window can read", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Package *k : readable)
		{
			const Json *v = k->cfg.find("version");
			if (v == nullptr || v->text.empty()) wrong.push_back(k->name);
		}
		report("every package stamps a version", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Package *k : readable)
			for (const std::string &w : settingsDeclaredTwice(k->cfg)) wrong.push_back(k->name + ": " + w);
		report("a setting has one declaration on every machine", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Package *k : readable)
			for (const std::string &w : soundRatesOutOfRange(k->cfg)) wrong.push_back(k->name + ": " + w);
		report("every sound rate a package states is a real one", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Package *k : readable)
			for (const std::string &w : labelsOfNoValue(k->cfg)) wrong.push_back(k->name + ": " + w);
		report("every option label names a value of its setting", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Package *k : readable)
			for (const std::string &w : toolFilesNamedAsChimeras(k->cfg)) wrong.push_back(k->name + ": " + w);
		report("every file a core's tool reads or writes has a name of its own", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Package *k : readable)
			for (const std::string &w : windowProblems(k->cfg, [k](const std::string &f) { return k->entries.count(f) > 0; }))
				wrong.push_back(k->name + ": " + w);
		report("every window a core declares has an id of its own and its .qml under windows/", wrong);
	}
	{
		/* a core's own Lua functions (issue 711): each a name a script can
		 * call, of its own, a help, arguments and values of the five types,
		 * only the last arguments optional, an example of its arguments */
		std::vector<std::string> wrong;
		for (const Package *k : readable)
			for (const std::string &w : lines(k->functionProblems)) wrong.push_back(k->name + ": " + w);
		report("every Lua function a core declares can be offered", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Package *k : readable)
			for (const std::string &w : unknownSettingTypes(k->cfg)) wrong.push_back(k->name + ": " + w);
		report("every setting type is one Chimera knows", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Package *k : readable)
			for (const std::string &w : glProfileProblems(k->cfg)) wrong.push_back(k->name + ": " + w);
		report("the OpenGL profile a package asks for is one Chimera knows", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Package *k : readable)
			for (const std::string &w : firmwareProblems(k->cfg)) wrong.push_back(k->name + ": " + w);
		report("every firmware entry's known dumps are hashes, and one that takes any file declares its size", wrong);
	}

	/* the shipped keys, judged on each core's newest package */
	{
		/* by the exact name, as the window binds them: "P1 A" is bound only by "P1 A" (chimera#284) */
		std::vector<std::string> wrong;
		for (const Package *k : fresh)
		{
			if (!k->hasKeybinds) continue;
			const std::vector<std::string> buttons = buttonsOf(k->cfg), axes = axesOf(k->cfg);
			if (buttons.empty() && axes.empty()) continue;
			if (const Json *all = k->keybinds.find("AllTrollers"))
				for (const auto &[controller, binds] : all->members)
					for (const auto &[button, keys] : binds.members)
						if (std::find(buttons.begin(), buttons.end(), button) == buttons.end())
							wrong.push_back(k->name + "/" + controller + ": " + button);
			if (const Json *all = k->keybinds.find("AllTrollersAnalog"))
				for (const auto &[controller, binds] : all->members)
					for (const auto &[axis, bind] : binds.members)
						if (std::find(axes.begin(), axes.end(), axis) == axes.end())
							wrong.push_back(k->name + "/" + controller + ": " + axis + " (an axis)");
		}
		report("keybinds only name controls the controller has", wrong);
	}
	{
		/* chimera#314: ares bound its sticks to "X1 LStickX", which nothing sends */
		std::vector<std::string> wrong;
		for (const Package *k : fresh)
		{
			if (!k->hasKeybinds) continue;
			if (const Json *all = k->keybinds.find("AllTrollers"))
				for (const auto &[controller, binds] : all->members)
					for (const auto &[button, keys] : binds.members)
						for (const std::string &part : split(keys.text, ",+"))
						{
							std::smatch m;
							if (!std::regex_match(part, m, gamepadPart)) continue;
							const bool known = m[1] == "X" ? controllerButtons.count(m[2].str()) > 0 : std::regex_match(m[2].str(), joystickButton);
							if (!known) wrong.push_back(k->name + "/" + controller + "/" + button + ": " + part);
						}
			if (const Json *all = k->keybinds.find("AllTrollersAnalog"))
				for (const auto &[controller, binds] : all->members)
					for (const auto &[axis, bind] : binds.members)
					{
						const Json *value = bind.find("Value");
						for (const std::string &part : split(value != nullptr ? value->text : std::string(), ","))
						{
							std::smatch m;
							if (!std::regex_match(part, m, gamepadPart)) continue;
							const std::string what = m[2].str();
							bool known;
							if (m[1] == "X")
								known = what.size() > 5 && what.compare(what.size() - 5, 5, " Axis") == 0 && controllerAxes.count(what.substr(0, what.size() - 5)) > 0;
							else
								known = std::regex_match(what, joystickAxis);
							if (!known) wrong.push_back(k->name + "/" + controller + "/" + axis + ": " + part + " (an axis)");
						}
					}
		}
		report("keybinds name gamepad inputs Chimera sends", wrong);
	}
	{
		/* issue 338: a picture of the controller is a PNG in the package, named by its licence list */
		std::vector<std::string> wrong;
		for (const Package *k : fresh)
			for (const Json *input : inputsOf(k->cfg))
			{
				const Json *pic = input->find("picture");
				if (pic == nullptr || pic->text.empty()) continue;
				auto it = k->entries.find(pic->text);
				if (it == k->entries.end())
				{
					wrong.push_back(k->name + ": " + pic->text + " is not in the package");
					continue;
				}
				static const unsigned char png[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
				if (it->second.size() < 8 || std::memcmp(it->second.data(), png, 8) != 0) wrong.push_back(k->name + ": " + pic->text + " is not a PNG");
				const std::string file = fs::path(pic->text).filename().string();
				if (k->entries.at("licenses/licenses.json").find(file) == std::string::npos)
					wrong.push_back(k->name + ": licenses/licenses.json does not name " + file);
			}
		report("a picture of the controller is a PNG the package licenses", wrong);
	}
	{
		/* found with chimera#336: 33 cores bound their directions to POV1, a second hat */
		std::vector<std::string> wrong;
		const std::regex hat(R"(^J\d+ POV(\d+)[UDLR]$)");
		for (const Package *k : fresh)
		{
			if (!k->hasKeybinds) continue;
			std::set<int> hats;
			if (const Json *all = k->keybinds.find("AllTrollers"))
				for (const auto &[controller, binds] : all->members)
					for (const auto &[button, keys] : binds.members)
						for (const std::string &part : split(keys.text, ",+"))
						{
							std::smatch m;
							if (std::regex_match(part, m, hat)) hats.insert(std::stoi(m[1].str()));
						}
			if (!hats.empty() && !hats.count(0))
			{
				std::string list;
				for (int h : hats) list += (list.empty() ? "POV" : "/POV") + std::to_string(h);
				wrong.push_back(k->name + " binds " + list + " and not POV0");
			}
		}
		report("keybinds name a joystick's first hat", wrong);
	}
	{
		/* chimera#317: sixteen cores shipped keys by names nothing sends */
		const std::set<std::string> keys = keyAndMouseButtons();
		static const std::map<std::string, std::string> merged = {{"LeftShift", "Shift"}, {"RightShift", "Shift"}, {"LeftCtrl", "Ctrl"},
			{"RightCtrl", "Ctrl"}, {"LeftAlt", "Alt"}, {"RightAlt", "Alt"}};
		const std::regex pad(R"(^[XJ]\d+ )");
		std::vector<std::string> wrong;
		for (const Package *k : fresh)
		{
			if (!k->hasKeybinds) continue;
			if (const Json *all = k->keybinds.find("AllTrollers"))
				for (const auto &[controller, binds] : all->members)
				{
					std::set<std::string> bound;
					for (const auto &[button, value] : binds.members)
						for (const std::string &part : split(value.text, ",+"))
						{
							if (part.empty()) continue;
							bound.insert(part);
							if (std::regex_search(part, pad)) continue;
							if (!keys.count(part)) wrong.push_back(k->name + "/" + controller + "/" + button + ": " + part);
						}
					for (const auto &[side, both] : merged)
						if (bound.count(side) && !bound.count(both))
							wrong.push_back(k->name + "/" + controller + ": " + side + " is bound but not " + both + ", the only one a default setup sends");
				}
			if (const Json *all = k->keybinds.find("AllTrollersAnalog"))
				for (const auto &[controller, binds] : all->members)
					for (const auto &[axis, bind] : binds.members)
					{
						const Json *value = bind.find("Value");
						for (const std::string &part : split(value != nullptr ? value->text : std::string(), ","))
						{
							if (part.empty() || std::regex_search(part, pad)) continue;
							if (!mouseAxes.count(part)) wrong.push_back(k->name + "/" + controller + "/" + axis + ": " + part + " (an axis bound to what is not one)");
						}
					}
		}
		report("keybinds name keys and mouse inputs Chimera sends", wrong);
	}
}

/* ---- the input roll's letters and headers ---- */

struct Controller
{
	std::string core, where;
	std::vector<std::string> buttons;
	std::vector<std::pair<std::string, std::string>> axes; /* name, header ("" none) */
	std::vector<bool> axisHeaded;
	bool declares = false;
	std::map<std::string, std::string> declared, headers;
	/* "tastudioColumns": what TAStudio shows by default (issue 544) */
	std::vector<std::string> shown;
};

/* "P2 Start" -> "Start"; "Reset" stays */
std::string bare(const std::string &button)
{
	const size_t space = button.find(' ');
	if (space > 1 && button[0] == 'P' && space + 1 < button.size()
		&& std::all_of(button.begin() + 1, button.begin() + static_cast<long>(space), [](char c) { return c >= '0' && c <= '9'; }))
		return button.substr(space + 1);
	return button;
}

std::string playerOf(const std::string &button)
{
	return bare(button) == button ? std::string("console") : button.substr(0, button.find(' '));
}

const std::string *letterOf(const Controller &c, const std::string &button)
{
	if (!c.declares) return nullptr;
	if (auto it = c.declared.find(button); it != c.declared.end()) return &it->second;
	if (auto it = c.declared.find(bare(button)); it != c.declared.end()) return &it->second;
	return nullptr;
}

/* issue 607: one to eight printable characters (UTF-8 code points, not bytes),
 * no space at either end. The engine's own rule is chimera::usableButtonHeader;
 * this suite reads packages through the C API only, so it states the rule itself. */
bool usableHeader(const std::string &h)
{
	size_t characters = 0, i = 0;
	while (i < h.size())
	{
		const unsigned char c = static_cast<unsigned char>(h[i]);
		size_t len = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
		if (len == 0 || i + len > h.size()) return false;
		uint32_t cp = len == 1 ? c : c & (0xFFu >> (len + 1));
		for (size_t k = 1; k < len; k++)
		{
			const unsigned char d = static_cast<unsigned char>(h[i + k]);
			if ((d & 0xC0) != 0x80) return false;
			cp = (cp << 6) | (d & 0x3Fu);
		}
		const uint32_t least[] = {0, 0, 0x80, 0x800, 0x10000};
		if (len > 1 && cp < least[len]) return false;
		if (cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) return false;
		const bool edge = i == 0 || i + len == h.size();
		if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp < 0xA0) || (cp == ' ' && edge)) return false;
		if (cp == 0xA0 || cp == 0xAD || (cp >= 0x2000 && cp <= 0x200F) || (cp >= 0x2028 && cp <= 0x202F) ||
			(cp >= 0x205F && cp <= 0x206F) || cp == 0x3000 || cp == 0xFEFF || (cp & 0xFFFE) == 0xFFFE || (cp >= 0xE000 && cp <= 0xF8FF))
			return false;
		i += len;
		if (++characters > 8) return false;
	}
	return characters > 0;
}

std::string headerOf(const Controller &c, const std::string &button)
{
	if (auto it = c.headers.find(button); it != c.headers.end()) return it->second;
	if (auto it = c.headers.find(bare(button)); it != c.headers.end()) return it->second;
	const std::string *l = letterOf(c, button);
	return l != nullptr ? *l : std::string();
}

std::vector<Controller> controllers(const std::vector<Package> &all)
{
	std::vector<Controller> out;
	auto read = [&](const std::string &core, const std::string &where, const Json *input) {
		if (input == nullptr) return;
		Controller c;
		c.core = core;
		c.where = where;
		if (const Json *b = input->find("buttons"))
			for (const Json &n : b->items) c.buttons.push_back(n.text);
		if (const Json *a = input->find("axes"))
			for (const Json &n : a->items)
			{
				const Json *name = n.find("name"), *header = n.find("header");
				c.axes.emplace_back(name != nullptr ? name->text : std::string(), header != nullptr ? header->text : std::string());
				c.axisHeaded.push_back(header != nullptr);
			}
		if (const Json *m = input->find("mnemonics"); m != nullptr && m->kind == Json::Kind::Object)
		{
			c.declares = true;
			for (const auto &[k, v] : m->members) c.declared[k] = v.text;
		}
		if (const Json *h = input->find("headers"); h != nullptr && h->kind == Json::Kind::Object)
			for (const auto &[k, v] : h->members) c.headers[k] = v.text;
		if (const Json *t = input->find("tastudioColumns"); t != nullptr)
			for (const Json &n : t->items) c.shown.push_back(n.kind == Json::Kind::String ? n.text : std::string("(not a name)"));
		out.push_back(std::move(c));
	};
	for (const Package &k : all)
	{
		if (!k.error.empty()) continue;
		read(k.name, "the package", k.cfg.find("input"));
		if (const Json *machines = k.cfg.find("machines"))
			for (const Json &m : machines->items)
			{
				const Json *label = m.find("label"), *id = m.find("id");
				read(k.name, label != nullptr ? label->text : id != nullptr ? id->text : "a machine", m.find("input"));
			}
	}
	return out;
}

void checkLetters(const std::vector<Package> &all)
{
	const std::vector<Controller> every = controllers(all);
	{
		/* the controls TAStudio shows by default are controls of that input
		 * (issue 544): a name misspelt would hide the control it meant */
		std::vector<std::string> wrong;
		for (const Controller &c : every)
			for (const std::string &n : c.shown)
			{
				bool known = std::find(c.buttons.begin(), c.buttons.end(), n) != c.buttons.end();
				for (const auto &a : c.axes) known = known || a.first == n;
				if (!known) wrong.push_back(c.core + " (" + c.where + "): " + n);
			}
		report("every control a core shows in TAStudio by default is one of its controls", wrong);
	}
	std::vector<const Controller *> declaring;
	for (const Controller &c : every)
		if (c.declares || std::find(c.axisHeaded.begin(), c.axisHeaded.end(), true) != c.axisHeaded.end()) declaring.push_back(&c);
	{
		/* a button left out gets the rule's guess: two columns of one pad come to share a letter */
		std::vector<std::string> wrong;
		for (const Controller *c : declaring)
			for (const std::string &b : c->buttons)
				if (letterOf(*c, b) == nullptr) wrong.push_back(c->core + " (" + c->where + "): " + b);
		report("a core that declares letters declares them all", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Controller *c : declaring)
			for (const auto &[name, letter] : c->declared)
				if (letter.size() != 1 || letter[0] <= ' ' || letter[0] >= 0x7F || letter[0] == '.' || letter[0] == '|')
					wrong.push_back(c->core + " (" + c->where + "): " + name + " = \"" + letter + "\"");
		report("every declared letter can be written", wrong);
	}
	{
		std::vector<std::string> wrong;
		for (const Controller *c : declaring)
		{
			std::set<std::string> names(c->buttons.begin(), c->buttons.end());
			for (const std::string &b : c->buttons) names.insert(bare(b));
			for (const auto &[name, letter] : c->declared)
				if (!names.count(name)) wrong.push_back(c->core + " (" + c->where + "): " + name);
		}
		report("no declaration names a control that is not there", wrong);
	}
	{
		/* five characters is enough for P1GSX, the longest a shipped controller needs */
		std::vector<std::string> wrong;
		for (const Controller *c : declaring)
			for (size_t i = 0; i < c->axes.size(); i++)
			{
				const auto &[name, header] = c->axes[i];
				if (!c->axisHeaded[i] || header.empty() || header.size() > 5)
					wrong.push_back(c->core + " (" + c->where + "): " + name + " -> " + (c->axisHeaded[i] ? "\"" + header + "\"" : std::string("no header")));
			}
		report("axis headers are declared and short", wrong);
	}
	{
		/* per player, over controllers small enough for it (a PlayStation 2's L2 and R2 once shared 'L' and 'R') */
		std::vector<std::string> wrong;
		for (const Controller *c : declaring)
		{
			if (!c->declares) continue;
			std::map<std::string, std::vector<std::string>> players;
			std::vector<std::string> order;
			for (const std::string &b : c->buttons)
			{
				if (!players.count(playerOf(b))) order.push_back(playerOf(b));
				players[playerOf(b)].push_back(b);
			}
			for (const std::string &p : order)
			{
				if (players[p].size() > 40) continue;
				std::map<std::string, std::string> byChar;
				for (const std::string &b : players[p])
				{
					const std::string *ch = letterOf(*c, b);
					if (ch == nullptr) continue;
					if (auto it = byChar.find(*ch); it != byChar.end())
						wrong.push_back(c->core + " (" + c->where + ") " + p + ": '" + *ch + "' is both " + it->second + " and " + b);
					else
						byChar[*ch] = b;
				}
			}
		}
		report("no two controls of one player share a letter", wrong);
	}
	{
		/* chimera#225: a header tells a button from its neighbours */
		std::vector<std::string> wrong;
		for (const Controller &c : every)
		{
			if (c.headers.empty()) continue;
			std::set<std::string> names(c.buttons.begin(), c.buttons.end());
			for (const std::string &b : c.buttons) names.insert(bare(b));
			for (const auto &[name, h] : c.headers)
			{
				if (!usableHeader(h))
					wrong.push_back(c.core + " (" + c.where + "): " + name + " = \"" + h + "\" is not a header");
				if (!names.count(name)) wrong.push_back(c.core + " (" + c.where + "): a header for " + name + ", which is not a button");
			}
			std::map<std::string, std::vector<std::string>> players;
			for (const std::string &b : c.buttons) players[playerOf(b)].push_back(b);
			for (const auto &[p, group] : players)
				for (const std::string &b : group)
				{
					if (!c.headers.count(b) && !c.headers.count(bare(b))) continue;
					for (const std::string &other : group)
						if (other != b && headerOf(c, other) == headerOf(c, b))
						{
							wrong.push_back(c.core + " (" + c.where + ") " + p + ": \"" + headerOf(c, b) + "\" heads both " + b + " and " + other);
							break;
						}
				}
		}
		report("a declared header is usable and heads one column", wrong);
	}
}

/* ---- the rules on packages made up here ---- */

Json parsed(const char *text)
{
	Json j;
	std::string error;
	if (!chimera::vm::json::parse(text, j, error)) std::fprintf(stderr, "bad test JSON: %s\n", error.c_str());
	return j;
}

void selfChecks()
{
	std::vector<std::string> wrong;
	auto expect = [&](bool ok, const std::string &what) {
		if (!ok) wrong.push_back(what);
	};
	{
		const Json cfg = parsed(R"({"coreName": "rates", "systemId": "SYS", "audio": {"samplesPerFrame": 2048, "rate": 48000},
			"machines": [{"id": "A", "when": ["a"], "audioRate": 64000}, {"id": "B", "when": ["b"], "audioRate": 6400}, {"id": "C", "when": ["c"]}]})");
		const std::vector<std::string> found = soundRatesOutOfRange(cfg);
		expect(found == std::vector<std::string>{"machine B: audioRate is 6400"}, "a sound rate no chip has is found");
	}
	{
		const char *head = R"({"machineSetting": "machine",
			"machines": [{"id": "HOME", "when": ["home"]}, {"id": "ARCADE", "when": ["arcade"]}],
			"settings": [{"name": "machine", "type": "enum", "options": ["home", "arcade"], "default": "home"},)";
		const Json shownOnly = parsed((std::string(head) + R"(
			{"name": "bios", "type": "enum", "options": ["home-rom"], "default": "home-rom", "exposedWhen": {"setting": "machine", "is": "home"}},
			{"name": "bios", "type": "enum", "options": ["arcade-rom"], "default": "arcade-rom", "exposedWhen": {"setting": "machine", "is": "arcade"}}]})").c_str());
		const std::vector<std::string> found = settingsDeclaredTwice(shownOnly);
		expect(found.size() == 2 && found[0].find("'bios'") != std::string::npos, "two declarations told apart only by exposedWhen are found");
		const Json byMachine = parsed((std::string(head) + R"(
			{"name": "bios", "type": "enum", "options": ["home-rom"], "default": "home-rom", "when": ["home"], "exposedWhen": {"setting": "machine", "is": "home"}},
			{"name": "bios", "type": "enum", "options": ["arcade-rom"], "default": "arcade-rom", "when": ["arcade"], "exposedWhen": {"setting": "machine", "is": "arcade"}}]})").c_str());
		expect(settingsDeclaredTwice(byMachine).empty(), "two declarations told apart by their machines pass");
		/* and the window gives the home machine its own: the home rom (New
		 * Project chooses a machine as soon as the package is chosen) */
		SettingsForm form;
		form.declare(byMachine.find("settings")->items, "machine");
		form.declareMachines(byMachine.find("machines")->items);
		form.setSlots("{}");
		form.setValues(parsed(R"({"machine": "home"})"));
		form.evaluate();
		const Json recorded = form.recorded();
		const Json *bios = recorded.find("bios");
		expect(bios != nullptr && bios->text == "home-rom",
			"the window gives a machine its own declaration's default (it gave " + chimera::vm::json::write(recorded) + ")");
	}
	{
		/* machines with only an id, no "when" list: a setting's "when" names
		 * them by id, and such a package passes as one with lists does */
		const Json idOnly = parsed(R"({"machineSetting": "model",
			"machines": [{"id": "GB"}, {"id": "SGB", "settingOverrides": {"palette": {"default": "sgb"}}}],
			"settings": [{"name": "model", "type": "enum", "options": ["GB", "SGB"], "default": "GB"},
			{"name": "palette", "type": "enum", "options": ["grey", "sgb"], "default": "grey"},
			{"name": "bootRom", "type": "enum", "options": ["dmg-boot"], "default": "dmg-boot", "when": ["GB"]},
			{"name": "bootRom", "type": "enum", "options": ["sgb-boot"], "default": "sgb-boot", "when": ["SGB"]}]})");
		expect(settingsDeclaredTwice(idOnly).empty(), "machines with only an id, a declaration each by id, pass");
		/* a declaration whose "when" is empty, or names a machine by a
		 * number, is for no machine, as the engine reads it: with another
		 * declaration of that name for every machine, none is there twice */
		const Json oddWhen = parsed(R"({"machineSetting": "model",
			"machines": [{"id": "A", "when": ["a"]}, {"id": "B", "when": ["1"]}],
			"settings": [{"name": "model", "type": "enum", "options": ["a", "1"], "default": "a"},
			{"name": "x", "type": "bool", "default": false, "when": []},
			{"name": "x", "type": "bool", "default": true},
			{"name": "y", "type": "bool", "default": false, "when": [1]},
			{"name": "y", "type": "bool", "default": true}]})");
		const std::vector<std::string> twice = settingsDeclaredTwice(oddWhen);
		expect(twice.empty(), "an empty \"when\" and a number in one name no machine, as in the engine" +
			(twice.empty() ? std::string() : " (found: " + twice.front() + ")"));
		/* and the window gives each machine its own */
		for (const char *model : {"GB", "SGB"})
		{
			SettingsForm form;
			form.declare(idOnly.find("settings")->items, "model");
			form.declareMachines(idOnly.find("machines")->items);
			form.setSlots("{}");
			form.setValues(parsed((std::string(R"({"model": ")") + model + "\"}").c_str()));
			form.evaluate();
			const Json recorded = form.recorded();
			const Json *boot = recorded.find("bootRom");
			const Json *palette = recorded.find("palette");
			const bool sgb = std::string(model) == "SGB";
			expect(boot != nullptr && boot->text == (sgb ? "sgb-boot" : "dmg-boot") && palette != nullptr && palette->text == (sgb ? "sgb" : "grey"),
				std::string("the window gives the machine ") + model + " with only an id its own settings (it gave " + chimera::vm::json::write(recorded) + ")");
		}
	}
	{
		const Json cfg = parsed(R"({"settings": [{"name": "bios", "type": "enum", "options": ["a-rom", "b-rom"], "default": "a-rom",
			"optionLabels": {"a-rom": "USA", "c-rom": "Japan"}}]})");
		expect(labelsOfNoValue(cfg) == std::vector<std::string>{"'bios' labels 'c-rom', which is not one of its values"}, "a label of no value is found");
	}
	{
		const Json cfg = parsed(R"({"settings": [{"name": "seed", "type": "unit", "default": 1}, {"name": "clock", "type": "datetime", "default": 946684800},
			{"name": "wide", "type": "ULong", "default": 1}, {"name": "guessed", "default": 3}]})");
		expect(unknownSettingTypes(cfg) == std::vector<std::string>{"'seed' is of type 'unit', which Chimera does not know"},
			"a setting type Chimera does not know is found");
	}
	{
		const Json cfg = parsed(R"({"tools": [{"id": "join", "inputs": [{"name": "rom"}, {"name": "settings"}], "outputs": [{"name": "joined"}]},
			{"id": "split", "inputs": [{"name": "joined"}], "outputs": [{"name": "tool"}]}]})");
		expect(toolFilesNamedAsChimeras(cfg) == std::vector<std::string>{
				"tool 'join' names a file 'settings', the name of a file Chimera gives every tool",
				"tool 'split' names a file 'tool', the name of a file Chimera gives every tool"},
			"a tool's file named as one Chimera gives every tool is found, and 'rom' is the tool's to use");
	}
	{
		const Json cfg = parsed(R"({"windows": [{"id": "monitor", "menu": "window.monitor", "qml": "windows/Monitor.qml"},
			{"id": "monitor", "menu": "m", "qml": "windows/Gone.qml"}, {"id": "outside", "menu": "m", "qml": "ui/Outside.qml"},
			{"id": "bare", "qml": "windows/Bare.txt"}]})");
		auto there = [](const std::string &f) { return f == "windows/Monitor.qml" || f == "ui/Outside.qml"; };
		expect(windowProblems(cfg, there) == std::vector<std::string>{
				"window 'monitor' is declared twice",
				"window 'monitor' is drawn by 'windows/Gone.qml', which the package does not have",
				"window 'outside' is drawn by 'ui/Outside.qml', which is no .qml file under windows/",
				"window 'bare' has no menu item",
				"window 'bare' is drawn by 'windows/Bare.txt', which is no .qml file under windows/"},
			"a core's windows declared twice, missing their file, outside windows/ or with no menu item are found");
		expect(windowProblems(parsed(R"({"windows": [{"id": "monitor", "menu": "window.monitor", "qml": "windows/Monitor.qml"}]})"), there).empty(),
			"a window declared once, its .qml under windows/, passes");
	}
	{
		/* a core's own Lua functions (issue 711): what keeps each out */
		auto problems = [](const std::string &json) { return lines(ce_function_declaration_problems(json.data(), json.size())); };
		expect(problems(R"({"luaFunctions": [{"name": "read_virtual", "help": "fn.read", "writes": false,
			"args": [{"name": "address", "type": "int", "help": "fn.a"}, {"name": "length", "type": "int", "help": "fn.n", "optional": true}],
			"returns": [{"type": "bytes", "help": "fn.r", "optional": true}], "example": [4096, 16]},
			{"name": "poke", "help": "fn.p", "writes": true, "args": [{"name": "bytes", "type": "bytes", "help": "fn.b"}], "example": ["00ff"]},
			{"name": "now", "help": "fn.now"}]})").empty() && problems("{}").empty(),
			"functions declared with every part right, and a package with none, pass");
		expect(problems(R"({"luaFunctions": {}})") == std::vector<std::string>{"luaFunctions: is not a list"},
			"a declaration that is not a list is found");
		expect(problems(R"({"luaFunctions": [{"name": "end", "help": "h"}, {"name": "__x", "help": "h"}, {"name": "2x", "help": "h"},
			{"name": "a.b", "help": "h"}, {"name": "ok", "help": "h"}, {"name": "ok", "help": "h"}, {"name": "nohelp"}]})")
				== std::vector<std::string>{
					"end: has no name a script can call (letters, digits and _, not first a digit or __, no Lua keyword, at most 64)",
					"__x: has no name a script can call (letters, digits and _, not first a digit or __, no Lua keyword, at most 64)",
					"2x: has no name a script can call (letters, digits and _, not first a digit or __, no Lua keyword, at most 64)",
					"a.b: has no name a script can call (letters, digits and _, not first a digit or __, no Lua keyword, at most 64)",
					"ok: is declared twice", "nohelp: has no help (a key of the package's tables)"},
			"a keyword, a name starting with __ or a digit, a dot, a name twice and no help are found");
		expect(problems(R"({"luaFunctions": [{"name": "f", "help": "h", "writes": 1,
			"args": [{"name": "a", "type": "table", "help": "h"}, {"type": "int", "help": "h", "optional": true}, {"name": "c", "type": "int"}],
			"returns": [{"type": "int", "help": "h", "optional": "yes"}], "example": [1]}]})")
				== std::vector<std::string>{"f.writes: is neither true nor false",
					"f.args[0]: is of no type Chimera knows (int, number, bool, text or bytes)", "f.args[1]: has no name",
					"f.args[2]: has no help (a key of the package's tables)",
					"f.args[2]: is needed after one that may be left out: only the last ones may be", "f.returns[0].optional: is neither true nor false",
					"f.example: is not a list of its arguments"},
			"a type Chimera does not know, an argument with no name or no help, a needed one after an optional one, a flag that is "
			"no boolean and an example of too few arguments are found");
		expect(problems(R"({"luaFunctions": [{"name": "g", "help": "h", "args": [{"name": "n", "type": "int", "help": "h"},
			{"name": "b", "type": "bytes", "help": "h"}], "example": [1.5, "0g"]}]})")
				== std::vector<std::string>{"g.example[0]: is not of type int", "g.example[1]: is not of type bytes (bytes are written as hex pairs)"},
			"an example's arguments not of their types are found");
		std::string many = R"({"luaFunctions": [{"name": "m", "help": "h", "args": [)";
		for (int i = 0; i < 17; i++) many += std::string(i ? ", " : "") + R"({"name": "a", "type": "int", "help": "h"})";
		expect(problems(many + "]}]}") == std::vector<std::string>{"m.args: has more than 16"}, "more than 16 arguments are found");
	}
	{
		expect(CoresViewModel::abiRefusal(parsed(R"({"abi": 1})")).empty() && CoresViewModel::abiRefusal(parsed("{}")).empty(),
			"guest ABI 1, said or not, runs");
		expect(CoresViewModel::abiRefusal(parsed(R"({"abi": 2})")).find("Update Chimera") != std::string::npos, "a newer guest ABI is refused, Chimera named");
		expect(CoresViewModel::abiRefusal(parsed(R"({"abi": 0})")).find("Update the core") != std::string::npos, "a retired guest ABI is refused, the core named");
	}
	{
		expect(runsOnProblems(parsed(R"({"runsOn": ["linux-x86_64", "macos-aarch64"]})")).empty(), "a package that lists two of the six runs on them");
		expect(runsOnProblems(parsed("{}")).size() == 1 && runsOnProblems(parsed(R"({"runsOn": []})")).size() == 1,
			"a package that does not say where it runs is found");
		expect(runsOnProblems(parsed(R"({"runsOn": ["linux-x64", "macos-aarch64"]})"))
				== std::vector<std::string>{"'runsOn' lists 'linux-x64', which is not one of the six"},
			"a name that is not one of the six is found");
	}
	{
		/* firmware that takes any file of its size, and names its known dumps (2026-12-04) */
		expect(firmwareProblems(parsed(R"({"firmware": [{"id": "bios", "size": 16, "sha1": "1293D68BF9643BC4F36954C1E80E38F39864528D",
			"label": "Rev 1", "acceptAny": true, "sha1s": ["DF5A0D2D49DE38FBD31CC2AAB8E62C8550E655C0",
			{"sha1": "CE31CFD83A86A850B5B110A3AC05B634F186C1F1", "label": "Rev 2"}]},
			{"id": "plain", "sha1": "not a hash at all, as older packages may have"}, {"id": "hinted", "size": 8, "nameHints": ["7i"]}]})")).empty(),
			"an entry that takes any file with its size and named dumps passes, and entries without the keys are read as before");
		expect(firmwareProblems(parsed(R"({"firmware": [{"id": "a", "acceptAny": "yes", "sha1": "1293D68BF9643BC4F36954C1E80E38F39864528D"},
			{"id": "b", "acceptAny": true}, {"id": "c", "size": 4, "sha1": "1293D68BF9643BC4F36954C1E80E38F39864528D",
			"sha1s": [{"sha1": "DF5A0D2D49DE38FBD31CC2AAB8E62C8550E655C0"}, 7, "1293d68bf9643bc4f36954c1e80e38f39864528d", "12AB"]},
			{"id": "d", "sha1s": {"sha1": "DF5A0D2D49DE38FBD31CC2AAB8E62C8550E655C0"}}]})"))
				== std::vector<std::string>{"'a': acceptAny is neither true nor false", "'b' takes any file but declares no size",
					"'b' takes any file but names no known dump", "'c': sha1s[0] is neither a hash nor {\"sha1\", \"label\"}",
					"'c': sha1s[1] is neither a hash nor {\"sha1\", \"label\"}", "'c' names 1293d68bf9643bc4f36954c1e80e38f39864528d twice",
					"'c': '12AB' is not a SHA-1 (40 hex digits)", "'d': sha1s is not a list"},
			"acceptAny that is no boolean, with no size or no known dump, a sha1s item with no label, a hash twice or short, and "
			"sha1s that is no list are found");
	}
	{
		/* the key and gamepad names a binding is checked against */
		const std::set<std::string> keys = keyAndMouseButtons();
		expect(keys.count("Number1") && keys.count("Enter") && keys.count("Shift") && keys.count("WMouse L") && !keys.count("D1") && !keys.count("Return"),
			"the key names are the window's (Number1, Enter; not D1, Return)");
		/* the wheel, a notch a one-frame press (issue 757); it is no axis */
		expect(keys.count("WMouse WheelUp") && keys.count("WMouse WheelDown") && !keys.count("WMouse Wheel") && !mouseAxes.count("WMouse WheelUp"),
			"the wheel's two directions are names a binding may use");
	}
	report("the rules, on packages made up here", wrong);
}

} // namespace

int main(int argc, char **argv)
{
	if (argc > 1 && std::strcmp(argv[1], "--self") == 0)
	{
		selfChecks();
		std::printf("%s: %d failed\n", failedChecks ? "FAIL" : "PASS", failedChecks);
		return failedChecks ? 1 : 0;
	}
	std::string folder = argc > 1 ? argv[1] : "";
	if (folder.empty())
		if (const char *env = std::getenv("CHIMERA_CORES_DIR")) folder = env;
	if (folder.empty()) folder = "build/Cores";
	const std::vector<Package> all = packagesIn(folder);
	if (all.empty())
	{
		std::printf("SKIP  no core packages in %s (a check with nothing to check proves nothing)\n", folder.c_str());
		return 77;
	}
	std::printf("%zu packages in %s\n", all.size(), folder.c_str());
	selfChecks();
	checkPackages(all);
	checkLetters(all);
	std::printf("%s: %d failed\n", failedChecks ? "FAIL" : "PASS", failedChecks);
	return failedChecks ? 1 : 0;
}
