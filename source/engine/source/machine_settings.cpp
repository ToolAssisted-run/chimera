/* machine_settings.cpp - which machine a package's settings choose, and the
 * settings that machine starts with (machine_settings.hpp). One rule for the
 * session, the machine id, chimera-run and the window.
 */

#include "chimera/engine.h"

#include "machine_settings.hpp"
#include "thread_string.hpp"

#include <cstring>
#include <string>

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

std::vector<std::string> ceMachineNames(const cJSON *config, const cJSON *machine, const cJSON *settings)
{
	std::vector<std::string> names;
	if (machine != nullptr)
	{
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
	/* a machine setting with no machines listed: its value is the machine */
	const char *settingName = textOf(config, "machineSetting");
	if (settingName == nullptr) return names;
	const cJSON *value = cJSON_GetObjectItemCaseSensitive(settings, settingName);
	const cJSON *decl = nullptr;
	cJSON_ArrayForEach(decl, cJSON_GetObjectItemCaseSensitive(config, "settings"))
	{
		if (value != nullptr) break;
		const char *name = textOf(decl, "name");
		if (name != nullptr && std::strcmp(name, settingName) == 0) value = cJSON_GetObjectItemCaseSensitive(decl, "default");
	}
	if (cJSON_IsString(value)) names.emplace_back(value->valuestring);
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
	const std::vector<std::string> names = ceMachineNames(config, machine, settings);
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
