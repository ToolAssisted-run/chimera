/* machine_settings.hpp - internal: which machine a package's settings choose,
 * which settings apply to that machine, and the value each starts with. The
 * session, the machine id and ce_package_settings use these, so the core, the
 * caches and the window all read one rule (docs/project.md, "One core, several
 * machines"). Not part of the ABI. */

#pragma once

#include "cJSON.h"

#include <string>
#include <vector>

/* The machine of a package of several (its "machines" array) that the
 * machine setting's value names: a machine whose "when" list holds the value,
 * or, for a machine with no "when" list, whose "id" is the value; a value
 * that names none is the first machine. The value is the one in settings (a
 * JSON object, may be NULL), else the machine setting's declared default.
 * NULL for a package of one machine. */
const cJSON *ceChooseMachine(const cJSON *config, const cJSON *settings);

/* The names the chosen machine answers to: its "when" values, or its id
 * when it has no "when" list. A package that names a machine setting but
 * lists no machines answers to the setting's value. Empty for a package of
 * one machine: every declaration applies to it. */
std::vector<std::string> ceMachineNames(const cJSON *config, const cJSON *machine, const cJSON *settings);

/* Whether a setting's declaration applies to the machine of these names: it
 * has no "when" list, the names are empty, or its "when" holds one of them. */
bool ceSettingApplies(const cJSON *decl, const std::vector<std::string> &names);

/* Every setting that applies to the machine these settings choose, once each
 * (the first declaration that applies), at the machine's default: its
 * "settingOverrides" default when it gives one, else the declaration's.
 * settings may be NULL. A new object the caller deletes. */
cJSON *ceMachineDefaults(const cJSON *config, const cJSON *settings);

/* The settings a package of the old rule gave a core for the settings a
 * project leaves out: every declaration's default, the first of each name,
 * whatever its "when" and whatever the machine's "settingOverrides". Kept
 * only so the machine id can tell which projects now start another machine
 * (design log, 2026-12-15). A new object the caller deletes. */
cJSON *ceFirstDeclaredDefaults(const cJSON *config);
