#pragma once
/* A bug report's first lines, as Chimera's issue form on GitHub asks for
 * them (Help > Report an Issue). They stay in English, the form's own
 * words: the report is read by Chimera's developers, as its logs are
 * (docs/translations.md). */

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace chimera::vm::issue_report {

struct Setting
{
	std::string label, value, standard;
};

struct Facts
{
	std::string build, core, os, cpu;
	/* the system the core runs, as the package names it, with its id
	 * (issue 698: a core of several systems says which) */
	std::string system;
	/* the core's renderer setting, at its default or not; none when the
	 * core declares none for this machine (issue 698) */
	std::optional<Setting> renderer;
	/* the graphics card: the one a core drew on through OpenGL, as its
	 * driver gives it, else the one the window draws on; "" when not known */
	std::string glRenderer, glVersion, windowGpu;
	unsigned threads = 0;
	uint64_t memory = 0;
	bool projectOpen = false, coreRunning = false;
	/* the open project's files: slot and file name */
	std::vector<std::pair<std::string, std::string>> files;
	/* the settings not at their defaults */
	std::vector<Setting> changed;
};

/* the build as the form names it, in its English whatever the window's
 * language: "Commit 1a2b3c4d5 (2026-10-26 18:35 CET)", the time left out
 * when it is not known */
std::string buildLine(const std::string &commit, const std::string &time);
/* the build, and the core open with its system and renderer (Chimera's
 * Copy Version Info); `core` "" for none open */
std::string versionLines(const std::string &build, const std::string &core, const std::string &system = "",
	const std::optional<Setting> &renderer = std::nullopt);
/* a renderer's line, after "Renderer: " (issue 698): its value, and its
 * default or that it is the default; or that the core has no renderer setting */
std::string rendererText(const std::optional<Setting> &renderer);
/* the system as a report names it: the package's name for it, and its id when that differs */
std::string systemText(const std::string &name, const std::string &id);
/* every first line of a report */
std::string firstLines(const Facts &facts);

} // namespace chimera::vm::issue_report
