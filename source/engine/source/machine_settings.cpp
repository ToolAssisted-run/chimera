/* machine_settings.cpp - which machine a package's settings choose, and the
 * settings that machine starts with (machine_settings.hpp). One rule for the
 * session, the machine id, chimera-run and the window.
 */

#include "chimera/engine.h"

#include "machine_settings.hpp"
#include "thread_string.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <vector>

namespace {

thread_local chimera::ThreadString g_settings; /* never destroyed: see thread_string.hpp */

const char *textOf(const cJSON *obj, const char *key)
{
	const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
	return cJSON_IsString(item) ? item->valuestring : nullptr;
}

/* the machine's names: its "when" values, or its id when it has no list */
bool machineIsNamed(const cJSON *machine, const char *value)
{
	if (value == nullptr) return false;
	const cJSON *when = cJSON_GetObjectItemCaseSensitive(machine, "when");
	if (cJSON_IsArray(when))
	{
		const cJSON *w = nullptr;
		cJSON_ArrayForEach(w, when)
			if (cJSON_IsString(w) && std::strcmp(w->valuestring, value) == 0) return true;
		return false;
	}
	const char *id = textOf(machine, "id");
	return id != nullptr && std::strcmp(id, value) == 0;
}

} // namespace

const cJSON *ceChooseMachine(const cJSON *config, const cJSON *settings)
{
	const cJSON *machines = cJSON_GetObjectItemCaseSensitive(config, "machines");
	if (!cJSON_IsArray(machines) || machines->child == nullptr) return nullptr;

	const char *settingName = textOf(config, "machineSetting");
	std::string chosen;
	if (settingName != nullptr)
	{
		/* the package's default first, then whatever the caller pinned */
		const cJSON *decl = nullptr;
		cJSON_ArrayForEach(decl, cJSON_GetObjectItemCaseSensitive(config, "settings"))
		{
			const char *name = textOf(decl, "name");
			if (name == nullptr || std::strcmp(name, settingName) != 0) continue;
			if (const char *d = textOf(decl, "default")) chosen = d;
			break;
		}
		const cJSON *pinned = cJSON_GetObjectItemCaseSensitive(settings, settingName);
		if (cJSON_IsString(pinned)) chosen = pinned->valuestring;
	}

	const cJSON *machine = nullptr;
	cJSON_ArrayForEach(machine, machines)
		if (machineIsNamed(machine, chosen.c_str())) return machine;
	/* a value naming no machine is the first one: a session always has a machine */
	return machines->child;
}

std::vector<std::string> ceMachineNames(const cJSON *machine)
{
	/* a package with no machines is one machine: no name, every declaration */
	std::vector<std::string> names;
	if (machine == nullptr) return names;
	const cJSON *when = cJSON_GetObjectItemCaseSensitive(machine, "when");
	if (cJSON_IsArray(when))
	{
		const cJSON *w = nullptr;
		cJSON_ArrayForEach(w, when)
			if (cJSON_IsString(w)) names.emplace_back(w->valuestring);
	}
	else if (const char *id = textOf(machine, "id"))
		names.emplace_back(id);
	return names;
}

bool ceSettingApplies(const cJSON *decl, const std::vector<std::string> &names)
{
	const cJSON *when = cJSON_GetObjectItemCaseSensitive(decl, "when");
	if (names.empty() || !cJSON_IsArray(when)) return true;
	const cJSON *w = nullptr;
	cJSON_ArrayForEach(w, when)
		if (cJSON_IsString(w))
			for (const std::string &n : names)
				if (n == w->valuestring) return true;
	return false;
}

cJSON *ceMachineDefaults(const cJSON *config, const cJSON *settings)
{
	cJSON *out = cJSON_CreateObject();
	const cJSON *machine = ceChooseMachine(config, settings);
	const std::vector<std::string> names = ceMachineNames(machine);
	const cJSON *overrides = cJSON_GetObjectItemCaseSensitive(machine, "settingOverrides");
	const cJSON *decl = nullptr;
	cJSON_ArrayForEach(decl, cJSON_GetObjectItemCaseSensitive(config, "settings"))
	{
		const char *name = textOf(decl, "name");
		if (name == nullptr || cJSON_GetObjectItemCaseSensitive(out, name) != nullptr || !ceSettingApplies(decl, names)) continue;
		const cJSON *value = cJSON_GetObjectItemCaseSensitive(decl, "default");
		const cJSON *own = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(overrides, name), "default");
		if (own != nullptr) value = own;
		if (value != nullptr) cJSON_AddItemToObject(out, name, cJSON_Duplicate(value, 1));
	}
	return out;
}

cJSON *ceFirstDeclaredDefaults(const cJSON *config)
{
	cJSON *out = cJSON_CreateObject();
	const cJSON *decl = nullptr;
	cJSON_ArrayForEach(decl, cJSON_GetObjectItemCaseSensitive(config, "settings"))
	{
		const char *name = textOf(decl, "name");
		const cJSON *value = cJSON_GetObjectItemCaseSensitive(decl, "default");
		if (name != nullptr && value != nullptr && cJSON_GetObjectItemCaseSensitive(out, name) == nullptr)
			cJSON_AddItemToObject(out, name, cJSON_Duplicate(value, 1));
	}
	return out;
}

extern "C" const char *ce_package_settings(const char *config_json, uint64_t config_len,
	const char *settings_json, uint64_t settings_len, uint64_t *len_out)
{
	if (len_out != nullptr) *len_out = 0;
	cJSON *config = config_json != nullptr ? cJSON_ParseWithLength(config_json, static_cast<size_t>(config_len)) : nullptr;
	cJSON *given = settings_json != nullptr && settings_len != 0
		? cJSON_ParseWithLength(settings_json, static_cast<size_t>(settings_len)) : cJSON_CreateObject();
	if (!cJSON_IsObject(config) || !cJSON_IsObject(given))
	{
		cJSON_Delete(config);
		cJSON_Delete(given);
		return nullptr;
	}
	cJSON *out = ceMachineDefaults(config, given);
	/* the given values over the defaults, a name the package no longer
	 * declares included: the run is the one the project asks for */
	const cJSON *g = nullptr;
	cJSON_ArrayForEach(g, given)
	{
		if (g->string == nullptr) continue;
		cJSON *dup = cJSON_Duplicate(g, 1);
		if (cJSON_GetObjectItemCaseSensitive(out, g->string) != nullptr) cJSON_ReplaceItemInObjectCaseSensitive(out, g->string, dup);
		else cJSON_AddItemToObject(out, g->string, dup);
	}
	char *printed = cJSON_PrintUnformatted(out);
	*g_settings = printed != nullptr ? printed : "{}";
	if (printed != nullptr) cJSON_free(printed);
	cJSON_Delete(out);
	cJSON_Delete(config);
	cJSON_Delete(given);
	if (len_out != nullptr) *len_out = g_settings->size();
	return g_settings->c_str();
}

namespace {

thread_local chimera::ThreadString g_shown;    /* never destroyed: see thread_string.hpp */
thread_local chimera::ThreadString g_recorded; /* likewise */
thread_local chimera::ThreadString g_slots;    /* likewise */

std::string printedOf(const cJSON *item, const char *fallback)
{
	char *printed = cJSON_PrintUnformatted(item);
	std::string out = printed != nullptr ? printed : fallback;
	if (printed != nullptr) cJSON_free(printed);
	return out;
}

/* a text the caller gives: NULL or "" for an empty object */
cJSON *givenObject(const char *json, uint64_t len)
{
	return json != nullptr && len != 0 ? cJSON_ParseWithLength(json, static_cast<size_t>(len)) : cJSON_CreateObject();
}

std::string effectiveSettingsJson(const cJSON *config, const cJSON *given)
{
	cJSON *effective = ceMachineDefaults(config, given);
	const cJSON *g = nullptr;
	cJSON_ArrayForEach(g, given)
	{
		if (g->string == nullptr) continue;
		cJSON *dup = cJSON_Duplicate(g, 1);
		if (cJSON_GetObjectItemCaseSensitive(effective, g->string) != nullptr) cJSON_ReplaceItemInObjectCaseSensitive(effective, g->string, dup);
		else cJSON_AddItemToObject(effective, g->string, dup);
	}
	const std::string values = printedOf(effective, "{}");
	cJSON_Delete(effective);
	return values;
}

/* [{"name", "index"}]: the declarations that apply to the machine the
 * settings choose and are shown for these files, judged on the settings the
 * machine would start with (its defaults, the given ones over them) */
cJSON *shownList(const cJSON *config, const char *slotsJson, uint64_t slotsLen, const cJSON *given)
{
	cJSON *out = cJSON_CreateArray();
	const cJSON *decls = cJSON_GetObjectItemCaseSensitive(config, "settings");
	if (!cJSON_IsArray(decls)) return out;
	const std::vector<std::string> names = ceMachineNames(ceChooseMachine(config, given));
	const std::string declText = printedOf(decls, "[]"), values = effectiveSettingsJson(config, given);
	uint64_t len = 0;
	const char *shown = ce_settings_evaluate(declText.data(), declText.size(), slotsJson != nullptr ? slotsJson : "{}",
		slotsJson != nullptr ? slotsLen : 2, values.data(), values.size(), &len);
	cJSON *list = shown != nullptr ? cJSON_ParseWithLength(shown, static_cast<size_t>(len)) : nullptr;
	const cJSON *e = nullptr;
	cJSON_ArrayForEach(e, list)
	{
		const cJSON *index = cJSON_GetObjectItemCaseSensitive(e, "index");
		const cJSON *decl = cJSON_IsNumber(index) ? cJSON_GetArrayItem(decls, index->valueint) : nullptr;
		if (decl != nullptr && ceSettingApplies(decl, names)) cJSON_AddItemToArray(out, cJSON_Duplicate(e, 1));
	}
	cJSON_Delete(list);
	return out;
}

/* the kinds of file a slot takes on this machine: the slot's own, narrowed to
 * the ones the machine claims when it claims any of them (a kind no machine
 * claims stays), lower case with no dot */
std::vector<std::string> slotKinds(const cJSON *config, const cJSON *machine, const cJSON *slot)
{
	auto lower = [](std::string t) {
		if (t.size() > 1 && t[0] == '.') t.erase(0, 1);
		for (char &c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return t;
	};
	auto in = [](const std::vector<std::string> &list, const std::string &k) { return std::find(list.begin(), list.end(), k) != list.end(); };
	std::vector<std::string> formats;
	const cJSON *f = nullptr;
	cJSON_ArrayForEach(f, cJSON_GetObjectItemCaseSensitive(slot, "formats"))
		if (cJSON_IsString(f)) formats.push_back(lower(f->valuestring));
	if (machine == nullptr || formats.empty()) return formats;
	auto claims = [&](const cJSON *m) {
		std::vector<std::string> out;
		const cJSON *e = nullptr;
		cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(m, "extensions"))
			if (e->string != nullptr) out.push_back(lower(e->string));
		return out;
	};
	const std::vector<std::string> mine = claims(machine);
	if (mine.empty() || std::none_of(formats.begin(), formats.end(), [&](const std::string &k) { return in(mine, k); })) return formats;
	std::vector<std::string> anyMachine;
	const cJSON *m = nullptr;
	cJSON_ArrayForEach(m, cJSON_GetObjectItemCaseSensitive(config, "machines"))
		for (const std::string &k : claims(m)) anyMachine.push_back(k);
	std::vector<std::string> claimed;
	for (const std::string &k : formats)
		if (in(mine, k) || !in(anyMachine, k)) claimed.push_back(k);
	return claimed.empty() ? formats : claimed;
}

} // namespace

extern "C" int32_t ce_package_machine(const char *config_json, uint64_t config_len, const char *settings_json, uint64_t settings_len)
{
	cJSON *config = config_json != nullptr ? cJSON_ParseWithLength(config_json, static_cast<size_t>(config_len)) : nullptr;
	cJSON *given = givenObject(settings_json, settings_len);
	int32_t at = -1;
	if (const cJSON *machine = ceChooseMachine(config, cJSON_IsObject(given) ? given : nullptr))
	{
		int32_t i = 0;
		const cJSON *m = nullptr;
		cJSON_ArrayForEach(m, cJSON_GetObjectItemCaseSensitive(config, "machines"))
		{
			if (m == machine) at = i;
			i++;
		}
	}
	cJSON_Delete(given);
	cJSON_Delete(config);
	return at;
}

extern "C" const char *ce_package_settings_shown(const char *config_json, uint64_t config_len, const char *slots_json, uint64_t slots_len,
	const char *settings_json, uint64_t settings_len, uint64_t *len_out)
{
	if (len_out != nullptr) *len_out = 0;
	cJSON *config = config_json != nullptr ? cJSON_ParseWithLength(config_json, static_cast<size_t>(config_len)) : nullptr;
	cJSON *given = givenObject(settings_json, settings_len);
	if (!cJSON_IsObject(config) || !cJSON_IsObject(given))
	{
		cJSON_Delete(config);
		cJSON_Delete(given);
		return nullptr;
	}
	cJSON *list = shownList(config, slots_json, slots_len, given);
	*g_shown = printedOf(list, "[]");
	cJSON_Delete(list);
	cJSON_Delete(config);
	cJSON_Delete(given);
	if (len_out != nullptr) *len_out = g_shown->size();
	return g_shown->c_str();
}

extern "C" const char *ce_package_new_project_settings(const char *config_json, uint64_t config_len, const char *slots_json,
	uint64_t slots_len, const char *settings_json, uint64_t settings_len, uint64_t *len_out)
{
	if (len_out != nullptr) *len_out = 0;
	cJSON *config = config_json != nullptr ? cJSON_ParseWithLength(config_json, static_cast<size_t>(config_len)) : nullptr;
	cJSON *given = givenObject(settings_json, settings_len);
	if (!cJSON_IsObject(config) || !cJSON_IsObject(given))
	{
		cJSON_Delete(config);
		cJSON_Delete(given);
		return nullptr;
	}
	cJSON *defaults = ceMachineDefaults(config, given);
	cJSON *out = cJSON_CreateObject();
	auto record = [&](const char *name) {
		if (name == nullptr || cJSON_GetObjectItemCaseSensitive(out, name) != nullptr) return;
		const cJSON *v = cJSON_GetObjectItemCaseSensitive(given, name);
		if (v == nullptr) v = cJSON_GetObjectItemCaseSensitive(defaults, name);
		if (v != nullptr) cJSON_AddItemToObject(out, name, cJSON_Duplicate(v, 1));
	};
	cJSON *list = shownList(config, slots_json, slots_len, given);
	const cJSON *e = nullptr;
	cJSON_ArrayForEach(e, list)
		record(cJSON_IsString(cJSON_GetObjectItemCaseSensitive(e, "name")) ? cJSON_GetObjectItemCaseSensitive(e, "name")->valuestring : nullptr);
	/* the machine's chooser is recorded like any other setting, shown or not:
	 * the slots and the engine's checks read it */
	const cJSON *machineSetting = cJSON_GetObjectItemCaseSensitive(config, "machineSetting");
	if (cJSON_IsString(machineSetting)) record(machineSetting->valuestring);
	*g_recorded = printedOf(out, "{}");
	cJSON_Delete(list);
	cJSON_Delete(out);
	cJSON_Delete(defaults);
	cJSON_Delete(config);
	cJSON_Delete(given);
	if (len_out != nullptr) *len_out = g_recorded->size();
	return g_recorded->c_str();
}

extern "C" const char *ce_package_slot_kinds(const char *config_json, uint64_t config_len, const char *slots_json, uint64_t slots_len,
	const char *settings_json, uint64_t settings_len, uint64_t *len_out)
{
	if (len_out != nullptr) *len_out = 0;
	cJSON *config = config_json != nullptr ? cJSON_ParseWithLength(config_json, static_cast<size_t>(config_len)) : nullptr;
	cJSON *slots = slots_json != nullptr ? cJSON_ParseWithLength(slots_json, static_cast<size_t>(slots_len)) : nullptr;
	cJSON *given = givenObject(settings_json, settings_len);
	cJSON *out = cJSON_CreateArray();
	const cJSON *machine = cJSON_IsObject(config) ? ceChooseMachine(config, cJSON_IsObject(given) ? given : nullptr) : nullptr;
	const cJSON *s = nullptr;
	cJSON_ArrayForEach(s, cJSON_GetObjectItemCaseSensitive(slots, "slots"))
	{
		const cJSON *id = cJSON_GetObjectItemCaseSensitive(s, "id");
		if (!cJSON_IsString(id)) continue;
		cJSON *item = cJSON_CreateObject();
		cJSON_AddStringToObject(item, "id", id->valuestring);
		cJSON *kinds = cJSON_AddArrayToObject(item, "kinds");
		for (const std::string &k : slotKinds(config, machine, s)) cJSON_AddItemToArray(kinds, cJSON_CreateString(k.c_str()));
		cJSON_AddItemToArray(out, item);
	}
	*g_slots = printedOf(out, "[]");
	cJSON_Delete(out);
	cJSON_Delete(given);
	cJSON_Delete(slots);
	cJSON_Delete(config);
	if (len_out != nullptr) *len_out = g_slots->size();
	return g_slots->c_str();
}

extern "C" const char *ce_package_slot_for_file(const char *config_json, uint64_t config_len, const char *slots_json,
	uint64_t slots_len, const char *settings_json, uint64_t settings_len, const char *file_name)
{
	std::string kind = file_name != nullptr ? file_name : "";
	const size_t slash = kind.find_last_of("/\\");
	if (slash != std::string::npos) kind.erase(0, slash + 1);
	const size_t dot = kind.find_last_of('.');
	kind = dot == std::string::npos ? std::string() : kind.substr(dot + 1);
	for (char &c : kind) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

	cJSON *config = config_json != nullptr ? cJSON_ParseWithLength(config_json, static_cast<size_t>(config_len)) : nullptr;
	cJSON *given = givenObject(settings_json, settings_len);
	const std::string values = cJSON_IsObject(config)
		? effectiveSettingsJson(config, cJSON_IsObject(given) ? given : nullptr)
		: printedOf(given, "{}");
	cJSON_Delete(config);
	cJSON_Delete(given);

	uint64_t exposedLen = 0;
	const char *exposedRaw = ce_slots_evaluate(slots_json != nullptr ? slots_json : "{}", slots_json != nullptr ? slots_len : 2,
		"{}", 2, values.data(), values.size(), &exposedLen);
	cJSON *exposedJson = exposedRaw != nullptr ? cJSON_ParseWithLength(exposedRaw, static_cast<size_t>(exposedLen)) : nullptr;
	std::vector<std::string> exposed;
	const cJSON *ex = nullptr;
	cJSON_ArrayForEach(ex, exposedJson)
		if (cJSON_IsString(ex)) exposed.push_back(ex->valuestring);
	cJSON_Delete(exposedJson);

	uint64_t len = 0;
	const char *list = ce_package_slot_kinds(config_json, config_len, slots_json, slots_len, settings_json, settings_len, &len);
	cJSON *slots = list != nullptr ? cJSON_ParseWithLength(list, static_cast<size_t>(len)) : nullptr;
	std::string fallbackAll, fallbackExposed, chosen;
	const cJSON *s = nullptr;
	cJSON_ArrayForEach(s, slots)
	{
		const cJSON *idObj = cJSON_GetObjectItemCaseSensitive(s, "id");
		if (!cJSON_IsString(idObj)) continue;
		const std::string id = idObj->valuestring;
		if (fallbackAll.empty()) fallbackAll = id;
		const bool isExposed = exposed.empty() || std::find(exposed.begin(), exposed.end(), id) != exposed.end();
		if (!isExposed) continue;
		if (fallbackExposed.empty()) fallbackExposed = id;
		const cJSON *k = nullptr;
		bool takes = false;
		cJSON_ArrayForEach(k, cJSON_GetObjectItemCaseSensitive(s, "kinds"))
			takes = takes || (cJSON_IsString(k) && kind == k->valuestring);
		if (takes)
		{
			chosen = id;
			break;
		}
	}
	cJSON_Delete(slots);
	if (chosen.empty()) chosen = !fallbackExposed.empty() ? fallbackExposed : fallbackAll;
	*g_slots = chosen;
	return g_slots->c_str();
}
