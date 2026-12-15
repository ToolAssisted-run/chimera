/* test_firmware.cpp - the firmware decision tree, pinned.
 *
 * Everything can affect whether firmware is needed: the core itself, the
 * game files chosen, the sync settings. The decisions nail each requirement
 * to ONE exact file or to nothing - variants of one id are separate entries
 * with disjoint conditions (a sync setting picks between them). An entry
 * that says "required": false is optional (user-decided, 2026-12-15). This
 * pins the evaluation: slot presence, slot extension, setting values, the
 * combinators, entry indices for same-id variants, whether each entry is
 * required, and the malformed-condition rule (asks for nothing).
 */

#include "chimera/engine.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

static std::string eval(const char *decl, const char *slots, const char *settings)
{
	uint64_t len = 0;
	const char *out = ce_firmware_evaluate(
		decl, std::strlen(decl),
		slots, std::strlen(slots),
		settings, std::strlen(settings),
		&len);
	return std::string(out, len);
}

int main(void)
{
	// a Famicom Disk System game needs the bios; a plain cartridge needs
	// NOTHING - not even a mention
	const char *fds =
		"[{\"id\":\"bios\",\"requiredWhen\":{\"slot\":\"rom\",\"extension\":\"fds\"}}]";
	assert(eval(fds, "{\"rom\":[\"game.fds\"]}", "{}")
		== "[{\"id\":\"bios\",\"index\":0,\"required\":true}]");
	assert(eval(fds, "{\"rom\":[\"game.nes\"]}", "{}") == "[]");

	// the Sega CD bios, nailed to ONE file by a sync setting: same id, one
	// entry per dump, the setting picks - the index says which entry applies
	const char *segacd =
		"[{\"id\":\"bios_cd\",\"requiredWhen\":{\"all\":[{\"slot\":\"cd\"},{\"setting\":\"cdBios\",\"is\":\"usa_1.10\"}]}},"
		"{\"id\":\"bios_cd\",\"requiredWhen\":{\"all\":[{\"slot\":\"cd\"},{\"setting\":\"cdBios\",\"is\":\"jpn_1.00\"}]}}]";
	assert(eval(segacd, "{\"cd\":[\"sonic cd.cue\"]}", "{\"cdBios\":\"usa_1.10\"}")
		== "[{\"id\":\"bios_cd\",\"index\":0,\"required\":true}]");
	assert(eval(segacd, "{\"cd\":[\"sonic cd.cue\"]}", "{\"cdBios\":\"jpn_1.00\"}")
		== "[{\"id\":\"bios_cd\",\"index\":1,\"required\":true}]");
	assert(eval(segacd, "{\"cart\":[\"sonic.md\"]}", "{\"cdBios\":\"usa_1.10\"}") == "[]");

	// a font-source setting either needs no firmware at all (the free font)
	// or exactly one file (the real one)
	const char *fonts =
		"[{\"id\":\"ltn0.pgf\",\"requiredWhen\":{\"setting\":\"fontSource\",\"is\":\"sony\"}}]";
	assert(eval(fonts, "{}", "{\"fontSource\":\"sony\"}")
		== "[{\"id\":\"ltn0.pgf\",\"index\":0,\"required\":true}]");
	assert(eval(fonts, "{}", "{\"fontSource\":\"bundled\"}") == "[]");

	// an entry without a condition always applies (a core that cannot start
	// without its bios, regardless of anything else)
	const char *always = "[{\"id\":\"boot\"}]";
	assert(eval(always, "{}", "{}") == "[{\"id\":\"boot\",\"index\":0,\"required\":true}]");

	// "required": false makes an entry optional, with or without a
	// condition; only the JSON value false does, so "no", 0 or null leave
	// it required
	const char *optional =
		"[{\"id\":\"eeprom\",\"required\":false},"
		"{\"id\":\"boot\",\"required\":true},"
		"{\"id\":\"word\",\"required\":\"no\"},"
		"{\"id\":\"zero\",\"required\":0},"
		"{\"id\":\"disk\",\"required\":false,\"requiredWhen\":{\"slot\":\"disk\"}},"
		"{\"id\":\"null\",\"required\":null}]";
	assert(eval(optional, "{}", "{}")
		== "[{\"id\":\"eeprom\",\"index\":0,\"required\":false},"
		   "{\"id\":\"boot\",\"index\":1,\"required\":true},"
		   "{\"id\":\"word\",\"index\":2,\"required\":true},"
		   "{\"id\":\"zero\",\"index\":3,\"required\":true},"
		   "{\"id\":\"null\",\"index\":5,\"required\":true}]");
	assert(eval(optional, "{\"disk\":[\"a.dsk\"]}", "{}").find("{\"id\":\"disk\",\"index\":4,\"required\":false}") != std::string::npos);

	// extension and membership conditions
	const char *byExt =
		"[{\"id\":\"cdrom_fw\",\"requiredWhen\":{\"any\":[{\"slot\":\"cd\",\"extension\":\"cue\"},{\"slot\":\"cd\",\"extension\":\"iso\"}]}},"
		"{\"id\":\"region_fw\",\"requiredWhen\":{\"setting\":\"region\",\"in\":[\"us\",\"eu\"]}}]";
	assert(eval(byExt, "{\"cd\":[\"disc.iso\"]}", "{\"region\":\"jp\"}")
		== "[{\"id\":\"cdrom_fw\",\"index\":0,\"required\":true}]");
	assert(eval(byExt, "{\"cd\":[\"notes.txt\"]}", "{\"region\":\"eu\"}")
		== "[{\"id\":\"region_fw\",\"index\":1,\"required\":true}]");

	// number and bool settings compare by their own type; not-combinator
	const char *typed =
		"[{\"id\":\"a\",\"requiredWhen\":{\"all\":[{\"setting\":\"n\",\"is\":3},{\"not\":{\"setting\":\"f\",\"is\":false}}]}}]";
	assert(eval(typed, "{}", "{\"n\":3,\"f\":true}") == "[{\"id\":\"a\",\"index\":0,\"required\":true}]");
	assert(eval(typed, "{}", "{\"n\":\"3\",\"f\":true}") == "[]");
	// 64-bit whole numbers a double cannot tell apart are told apart (issue 358)
	const char *wide = "[{\"id\":\"w\",\"requiredWhen\":{\"setting\":\"seed\",\"is\":9007199254740993}}]";
	assert(eval(wide, "{}", "{\"seed\":9007199254740993}") == "[{\"id\":\"w\",\"index\":0,\"required\":true}]");
	assert(eval(wide, "{}", "{\"seed\":9007199254740992}") == "[]");

	// a malformed condition asks for nothing rather than for everything
	const char *broken =
		"[{\"id\":\"x\",\"requiredWhen\":{\"nonsense\":1}},{\"id\":\"y\",\"requiredWhen\":\"what\"}]";
	assert(eval(broken, "{\"any\":[\"thing.bin\"]}", "{\"any\":1}") == "[]");
	assert(eval("not json at all", "{}", "{}") == "[]");

	// ---- the same tree gates SYNC SETTINGS ----

	auto evalSettings = [](const char *decl, const char *slots, const char *settings)
	{
		uint64_t len = 0;
		const char *out = ce_settings_evaluate(
			decl, std::strlen(decl), slots, std::strlen(slots),
			settings, std::strlen(settings), &len);
		return std::string(out, len);
	};

	// a Game Gear cart exposes its sound chip, a Genesis cart its own; the
	// always-exposed region knob survives either way
	const char *gpgx =
		"[{\"name\":\"region\"},"
		"{\"name\":\"ggSoundChip\",\"exposedWhen\":{\"slot\":\"cart\",\"extension\":\"gg\"}},"
		"{\"name\":\"mdSoundChip\",\"exposedWhen\":{\"slot\":\"cart\",\"extension\":\"md\"}}]";
	assert(evalSettings(gpgx, "{\"cart\":[\"sonic.gg\"]}", "{}")
		== "[{\"name\":\"region\",\"index\":0},{\"name\":\"ggSoundChip\",\"index\":1}]");
	assert(evalSettings(gpgx, "{\"cart\":[\"sonic.md\"]}", "{}")
		== "[{\"name\":\"region\",\"index\":0},{\"name\":\"mdSoundChip\",\"index\":2}]");

	// a setting can gate a further setting (cascade re-evaluated by the form)
	const char *cascade =
		"[{\"name\":\"expansion\"},"
		"{\"name\":\"expansionRam\",\"exposedWhen\":{\"setting\":\"expansion\",\"is\":true}}]";
	assert(evalSettings(cascade, "{}", "{\"expansion\":true}")
		== "[{\"name\":\"expansion\",\"index\":0},{\"name\":\"expansionRam\",\"index\":1}]");
	assert(evalSettings(cascade, "{}", "{\"expansion\":false}")
		== "[{\"name\":\"expansion\",\"index\":0}]");

	// same-name variants: which entry applies (and so which options/default)
	// follows the files, exactly like the firmware variants
	const char *variants =
		"[{\"name\":\"soundChip\",\"exposedWhen\":{\"slot\":\"cart\",\"extension\":\"gg\"}},"
		"{\"name\":\"soundChip\",\"exposedWhen\":{\"slot\":\"cart\",\"extension\":\"md\"}}]";
	assert(evalSettings(variants, "{\"cart\":[\"x.md\"]}", "{}")
		== "[{\"name\":\"soundChip\",\"index\":1}]");

	// ---- the settings a core starts with (design log, 2026-12-15): each
	// setting that applies to the chosen machine, once, at that machine's
	// default; the project's values over them ----
	auto startsWith = [](const std::string &config, const char *settings) {
		uint64_t len = 0;
		const char *out = ce_package_settings(config.data(), config.size(), settings, std::strlen(settings), &len);
		return out != nullptr ? std::string(out, len) : std::string("NULL");
	};
	const std::string boards = R"({"machineSetting": "machine",
		"settings": [{"name": "machine", "default": "home"},
		             {"name": "bios", "default": "h1", "when": ["home"]},
		             {"name": "bios", "default": "a1", "when": ["arcade", "board"]},
		             {"name": "ram", "default": 64},
		             {"name": "pad", "default": "x", "when": ["home"]}],
		"machines": [{"id": "HOME", "when": ["home"]},
		             {"id": "ARCADE", "when": ["arcade"]},
		             {"id": "BOARD", "when": ["board"], "settingOverrides": {"ram": {"default": 32}, "bios": {"default": "b1"}}}]})";
	assert(startsWith(boards, "{}") == R"({"machine":"home","bios":"h1","ram":64,"pad":"x"})");
	assert(startsWith(boards, R"({"machine":"arcade"})") == R"({"machine":"arcade","bios":"a1","ram":64})");
	assert(startsWith(boards, R"({"machine":"board"})") == R"({"machine":"board","bios":"b1","ram":32})");
	// the project's own value, once, and a name the package no longer declares kept
	assert(startsWith(boards, R"({"machine":"arcade","bios":"a2","gone":1})")
		== R"({"machine":"arcade","bios":"a2","ram":64,"gone":1})");
	// a value that names no machine is the first machine
	assert(startsWith(boards, R"({"machine":"other"})") == R"({"machine":"other","bios":"h1","ram":64,"pad":"x"})");
	// machines with only an id: the value names the id
	const std::string ids = R"({"machineSetting": "model",
		"settings": [{"name": "model", "default": "GB"}, {"name": "border", "default": true, "when": ["SGB"]}],
		"machines": [{"id": "GB"}, {"id": "SGB"}]})";
	assert(startsWith(ids, "{}") == R"({"model":"GB"})");
	assert(startsWith(ids, R"({"model":"SGB"})") == R"({"model":"SGB","border":true})");
	// a machine setting with no machines listed: one machine, every declaration, as before
	const std::string bare = R"({"machineSetting": "machine",
		"settings": [{"name": "machine", "default": "pc"}, {"name": "sound", "default": "sb", "when": ["pc"]},
		             {"name": "fm", "default": true, "when": ["pc98"]}]})";
	assert(startsWith(bare, "{}") == R"({"machine":"pc","sound":"sb","fm":true})");
	assert(startsWith(bare, R"({"machine":"pc98"})") == R"({"machine":"pc98","sound":"sb","fm":true})");
	// a package of one machine: every declaration, the first of a name
	assert(startsWith(R"({"settings": [{"name": "a", "default": 1}, {"name": "a", "default": 2}]})", "") == R"({"a":1})");
	// not JSON objects: nothing
	assert(startsWith("[]", "{}") == "NULL" && startsWith("{}", "[1]") == "NULL");

	// ---- what a new project records, for New Project and chimera-run alike
	// (design log, 2026-12-15): the machine the values choose, the settings
	// shown for it (judged on what it would start with), each at the given
	// value else that machine's default; the slot a game goes in ----
	auto text = [](const char *out, uint64_t len) { return out != nullptr ? std::string(out, len) : std::string("NULL"); };
	auto machineOf = [](const std::string &config, const char *settings) {
		return ce_package_machine(config.data(), config.size(), settings, std::strlen(settings));
	};
	assert(machineOf(boards, "{}") == 0 && machineOf(boards, R"({"machine":"arcade"})") == 1);
	assert(machineOf(boards, R"({"machine":"board"})") == 2 && machineOf(boards, R"({"machine":"other"})") == 0);
	assert(machineOf(ids, R"({"model":"SGB"})") == 1 && machineOf(bare, "{}") == -1);
	// a setting shown only when the board's own default holds
	const std::string shownBoards = R"({"machineSetting": "machine",
		"settings": [{"name": "machine", "default": "home"},
		             {"name": "bios", "default": "h1", "when": ["home"]},
		             {"name": "bios", "default": "a1", "when": ["arcade", "board"]},
		             {"name": "ram", "default": 64},
		             {"name": "fast", "default": false, "exposedWhen": {"setting": "ram", "is": 32}},
		             {"name": "cart", "default": "none", "exposedWhen": {"slot": "rom"}}],
		"machines": [{"id": "HOME", "when": ["home"]},
		             {"id": "BOARD", "when": ["board"], "settingOverrides": {"ram": {"default": 32}, "bios": {"default": "b1"}}}]})";
	auto shownFor = [&](const char *slots, const char *settings) {
		uint64_t len = 0;
		const char *out = ce_package_settings_shown(shownBoards.data(), shownBoards.size(), slots, std::strlen(slots), settings, std::strlen(settings), &len);
		return text(out, len);
	};
	assert(shownFor("{}", "{}") == R"([{"name":"machine","index":0},{"name":"bios","index":1},{"name":"ram","index":3}])");
	assert(shownFor("{}", R"({"machine":"board"})")
		== R"([{"name":"machine","index":0},{"name":"bios","index":2},{"name":"ram","index":3},{"name":"fast","index":4}])");
	assert(shownFor(R"({"rom":["g.bin"]})", R"({"machine":"board","ram":64})")
		== R"([{"name":"machine","index":0},{"name":"bios","index":2},{"name":"ram","index":3},{"name":"cart","index":5}])");
	auto recorded = [&](const char *slots, const char *settings) {
		uint64_t len = 0;
		const char *out = ce_package_new_project_settings(shownBoards.data(), shownBoards.size(), slots, std::strlen(slots), settings,
			std::strlen(settings), &len);
		return text(out, len);
	};
	assert(recorded("{}", "{}") == R"({"machine":"home","bios":"h1","ram":64})");
	// the board's own defaults, and a given value of a setting not shown left out
	assert(recorded("{}", R"({"machine":"board","gone":1})") == R"({"machine":"board","bios":"b1","ram":32,"fast":false})");
	assert(recorded(R"({"rom":["g.bin"]})", R"({"machine":"board","fast":true})") == R"({"machine":"board","bios":"b1","ram":32,"fast":true,"cart":"none"})");
	// the machine setting is recorded even where it is not declared
	const std::string undeclared = R"({"machineSetting": "m", "settings": [], "machines": [{"id": "A"}, {"id": "B"}]})";
	{
		uint64_t len = 0;
		const char *out = ce_package_new_project_settings(undeclared.data(), undeclared.size(), "{}", 2, R"({"m":"B"})", 9, &len);
		assert(text(out, len) == R"({"m":"B"})");
	}
	assert(recorded("{}", "[1]") == "NULL");
	// the slot kinds a machine takes: a slot's kinds narrowed to the ones the
	// machine claims, a kind no machine claims kept, with or without a dot
	const std::string handhelds = R"({"machineSetting": "system",
		"settings": [{"name": "system", "default": "gb"}],
		"machines": [{"id": "GB", "when": ["gb"], "extensions": {".gb": "GB"}},
		             {"id": "GBC", "when": ["gbc"], "extensions": {"gbc": "GBC"}}]})";
	const std::string handheldSlots = R"({"slots": [{"id": "rom", "formats": ["GB", ".gbc", "zip"]}, {"id": "save", "formats": [".SAV"]}]})";
	auto kinds = [&](const char *settings) {
		uint64_t len = 0;
		const char *out = ce_package_slot_kinds(handhelds.data(), handhelds.size(), handheldSlots.data(), handheldSlots.size(), settings,
			std::strlen(settings), &len);
		return text(out, len);
	};
	assert(kinds("{}") == R"([{"id":"rom","kinds":["gb","zip"]},{"id":"save","kinds":["sav"]}])");
	assert(kinds(R"({"system":"gbc"})") == R"([{"id":"rom","kinds":["gbc","zip"]},{"id":"save","kinds":["sav"]}])");
	auto slotFor = [&](const std::string &slots, const char *settings, const char *file) {
		return std::string(ce_package_slot_for_file(handhelds.data(), handhelds.size(), slots.data(), slots.size(), settings, std::strlen(settings), file));
	};
	assert(slotFor(handheldSlots, "{}", "/games/Save.SAV") == "save");
	assert(slotFor(handheldSlots, R"({"system":"gbc"})", "C:\\games\\Game.GBC") == "rom");
	assert(slotFor(handheldSlots, "{}", "noextension") == "rom");
	assert(slotFor(R"({"slots": [{"id": "a", "formats": ["x"]}, {"id": "b", "formats": ["sav"]}]})", "{}", "f.sav") == "b");
	assert(slotFor("{}", "{}", "game.gb").empty());
	// slots hidden by exposedWhen are skipped (a link slot hidden on single-machine presets)
	const std::string gatedSlots = R"({"slots": [
		{"id": "game2", "formats": ["gb"], "exposedWhen": {"setting": "model", "is": "LINK2"}},
		{"id": "game", "formats": ["gb", "gbc", "sgb"]}]})";
	const std::string gatedCfg = R"({"machineSetting": "model",
		"settings": [{"name": "model", "default": "GB"}],
		"machines": [{"id": "GB", "when": ["GB"], "extensions": {".gb": "GB"}},
		             {"id": "LINK2", "when": ["LINK2"]}]})";
	auto gatedFor = [&](const char *settings, const char *file) {
		return std::string(ce_package_slot_for_file(gatedCfg.data(), gatedCfg.size(), gatedSlots.data(), gatedSlots.size(),
			settings, std::strlen(settings), file));
	};
	assert(gatedFor("{}", "rom.gb") == "game");
	assert(gatedFor("{}", "rom.unknown") == "game");
	assert(gatedFor(R"({"model":"LINK2"})", "rom.gb") == "game2");

	// ---- and the SLOTS themselves: filling one can rule out another ----

	auto evalSlots = [](const char *decl, const char *slots)
	{
		uint64_t len = 0;
		const char *out = ce_slots_evaluate(decl, std::strlen(decl), slots, std::strlen(slots), "{}", 2, &len);
		return std::string(out, len);
	};

	const char *exclusive =
		"{\"slots\":["
		"{\"id\":\"cart\",\"exposedWhen\":{\"not\":{\"slot\":\"fds\"}}},"
		"{\"id\":\"fds\",\"exposedWhen\":{\"not\":{\"slot\":\"cart\"}}}]}";
	assert(evalSlots(exclusive, "{}") == "[\"cart\",\"fds\"]");
	assert(evalSlots(exclusive, "{\"fds\":[\"zelda.fds\"]}") == "[\"fds\"]");
	assert(evalSlots(exclusive, "{\"cart\":[\"smb.nes\"]}") == "[\"cart\"]");

	std::printf("firmware: all assertions passed\n");
	return 0;
}
