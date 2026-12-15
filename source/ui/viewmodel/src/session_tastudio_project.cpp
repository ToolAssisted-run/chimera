/* session_tastudio_project.cpp - TAStudio's part of the project file: its
 * "o", with the Greenzone box's GreenzonePeriod, the piano roll's Columns
 * and what the view models keep there. Read when a project opens and put in
 * the project for a save; part of SessionViewModel (session_vm.cpp is the
 * rest). It stays in the view model, not in the engine (user-decided,
 * 2026-12-15: the recommended answer, accepted with the others): only the
 * window reads and writes it. */
#include "chimera/vm/session_vm.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "chimera/engine.h"
#include "chimera/vm/json.hpp"

namespace chimera::vm {

std::function<void()> SessionViewModel::readTastudioPartOnMachine(ce_project *p)
{
	std::function<void()> columnsLater;
	int64_t period = 1;
	uint64_t tlen = 0;
	json::Json tastudio;
	std::string terr;
	if (const char *t = ce_project_tastudio_text(p, &tlen);
		t != nullptr && tlen > 0 && json::parse(std::string_view(t, static_cast<size_t>(tlen)), tastudio, terr))
		if (const json::Json *o = tastudio.find("o"))
			if (const json::Json *g = o->find("GreenzonePeriod")) period = std::max<int64_t>(0, static_cast<int64_t>(g->number()));
	periodM_.store(period);
	later([this, period] { greenzonePeriod.set(period); });
	/* the piano roll's columns: the first roll's hidden ones, as
	 * Chimera's TAStudio saved them; none saved, its defaults */
	std::vector<std::string> hidden, held;
	bool saved = false;
	if (const json::Json *o = tastudio.find("o"))
		if (const json::Json *rolls = o->find("Columns"); rolls != nullptr && rolls->kind == json::Json::Kind::Array && !rolls->items.empty())
		{
			saved = true;
			for (const json::Json &c : rolls->items[0].items)
			{
				const json::Json *name = c.find("Name");
				const json::Json *visible = c.find("Visible");
				const json::Json *emphasis = c.find("Emphasis");
				if (name != nullptr && visible != nullptr && visible->kind == json::Json::Kind::Bool && !visible->boolean)
					hidden.push_back(name->text);
				if (name != nullptr && name->text != "CursorColumn" && name->text != "FrameColumn" && emphasis != nullptr &&
					emphasis->kind == json::Json::Kind::Bool && emphasis->boolean)
					held.push_back(name->text);
			}
		}
	/* given once the window has this machine's buttons (adoptOnMachine,
	 * below): a project with none saved hides by them */
	columnsLater = [this, held, hidden, saved] {
		autoHeldColumnsLoaded.emit(held);
		if (saved) hiddenColumnsLoaded.emit(hidden);
		else loadDefaultColumns();
	};
	/* the rest of TAStudio's part, for the view models that keep it */
	std::map<std::string, std::string> members;
	if (const json::Json *o = tastudio.find("o"))
		for (const auto &[k, v] : o->members) members[k] = json::write(v);
	tastudioMembersM_.clear();
	later([this, members] { tastudioLoaded.emit(members); });
	return columnsLater;
}

void SessionViewModel::writeTastudioPartOnMachine()
{
	uint64_t tlen = 0;
	json::Json tastudio;
	std::string terr;
	const char *t = ce_project_tastudio_text(projectM_, &tlen);
	if (t == nullptr || tlen == 0 || !json::parse(std::string_view(t, static_cast<size_t>(tlen)), tastudio, terr) ||
		tastudio.kind != json::Json::Kind::Object)
	{
		tastudio = json::Json();
		tastudio.kind = json::Json::Kind::Object;
	}
	json::Json *o = nullptr;
	for (auto &[k, v] : tastudio.members)
		if (k == "o") o = &v;
	if (o == nullptr || o->kind != json::Json::Kind::Object)
	{
		if (o == nullptr)
		{
			tastudio.members.emplace_back("o", json::Json());
			o = &tastudio.members.back().second;
		}
		*o = json::Json();
		o->kind = json::Json::Kind::Object;
	}
	/* a type name older projects carry there, which nothing reads */
	o->members.erase(std::remove_if(o->members.begin(), o->members.end(), [](const auto &m) { return m.first == "$type"; }),
		o->members.end());
	bool set = false;
	for (auto &[k, v] : o->members)
		if (k == "GreenzonePeriod")
		{
			v = json::Json::integer(periodM_.load());
			set = true;
		}
	if (!set) o->members.emplace_back("GreenzonePeriod", json::Json::integer(periodM_.load()));
	/* the piano roll's columns: shown or hidden on the project's own
	 * entries (their widths and the rest left as Chimera saved them),
	 * else a roll of Chimera's shape */
	json::Json *rolls = nullptr;
	for (auto &[k, v] : o->members)
		if (k == "Columns" && v.kind == json::Json::Kind::Array && !v.items.empty()) rolls = &v;
	json::Json fresh;
	std::string ferr;
	const bool haveFresh = !freshColumnsM_.empty() && json::parse(freshColumnsM_, fresh, ferr);
	if (rolls != nullptr && haveFresh)
	{
		for (json::Json &roll : rolls->items)
			for (json::Json &c : roll.items)
			{
				const json::Json *name = c.find("Name");
				if (name == nullptr || name->text == "CursorColumn" || name->text == "FrameColumn") continue;
				const bool hide = std::find(hiddenColumnsM_.begin(), hiddenColumnsM_.end(), name->text) != hiddenColumnsM_.end();
				const bool emphasis = std::find(autoHeldColumnsM_.begin(), autoHeldColumnsM_.end(), name->text) != autoHeldColumnsM_.end();
				for (auto &[ck, cv] : c.members)
				{
					if (ck == "Visible") cv = json::Json::boolean_(!hide);
					if (ck == "Emphasis") cv = json::Json::boolean_(emphasis);
				}
			}
	}
	else if (haveFresh)
	{
		for (json::Json &c : fresh.items)
			if (const json::Json *name = c.find("Name"))
			{
				const bool emphasis = std::find(autoHeldColumnsM_.begin(), autoHeldColumnsM_.end(), name->text) != autoHeldColumnsM_.end();
				for (auto &[ck, cv] : c.members)
					if (ck == "Emphasis") cv = json::Json::boolean_(emphasis);
			}
		json::Json all;
		all.kind = json::Json::Kind::Array;
		all.items.push_back(fresh);
		o->members.emplace_back("Columns", all);
	}
	/* what the view models keep there, over what the project had */
	for (const auto &[name, text] : tastudioMembersM_)
	{
		json::Json value;
		std::string verr;
		if (!json::parse(text, value, verr)) continue;
		bool there = false;
		for (auto &[k, v] : o->members)
			if (k == name)
			{
				v = value;
				there = true;
			}
		if (!there) o->members.emplace_back(name, value);
	}
	const char *err = nullptr;
	ce_project_set_tastudio_text(projectM_, json::write(tastudio).c_str(), &err);
}

void SessionViewModel::setAutoHeldColumns(const std::vector<std::string> &names)
{
	submit([this, names] { autoHeldColumnsM_ = names; });
}

void SessionViewModel::setTastudioMember(const std::string &name, const std::string &json)
{
	submit([this, name, json] { tastudioMembersM_[name] = json; });
}

void SessionViewModel::setHiddenColumns(const std::vector<std::string> &names)
{
	/* a roll of Chimera's shape: its cursor and frame columns, then a column
	 * a control, named, its header (else mnemonic) for a label, as a new piano roll makes */
	json::Json roll;
	roll.kind = json::Json::Kind::Array;
	auto column = [&](const std::string &name, const std::string &text, bool visible, bool rotatable) {
		json::Json c;
		c.kind = json::Json::Kind::Object;
		c.members.emplace_back("VerticalWidth", json::Json::integer(10));
		c.members.emplace_back("HorizontalHeight", json::Json::integer(10));
		c.members.emplace_back("Left", json::Json::integer(0));
		c.members.emplace_back("Right", json::Json::integer(0));
		c.members.emplace_back("Name", json::Json::string(name));
		c.members.emplace_back("Text", json::Json::string(text));
		c.members.emplace_back("Visible", json::Json::boolean_(visible));
		c.members.emplace_back("Emphasis", json::Json::boolean_(false));
		c.members.emplace_back("Rotatable", json::Json::boolean_(rotatable));
		roll.items.push_back(c);
	};
	auto shown = [&names](const std::string &n) { return std::find(names.begin(), names.end(), n) == names.end(); };
	column("CursorColumn", "", true, false);
	column("FrameColumn", "Frame#", true, true);
	for (size_t b = 0; b < buttonNames_.size(); b++)
	{
		/* the package's header for it, else its mnemonic (what the roll heads it with) */
		const std::string mn = b < buttonHeaders_.size() && !buttonHeaders_[b].empty() ? buttonHeaders_[b]
			: b < mnemonics_.size() && mnemonics_[b] != '.' ? std::string(1, mnemonics_[b]) : buttonNames_[b];
		column(buttonNames_[b], mn, shown(buttonNames_[b]), false);
	}
	for (const Axis &a : axes_) column(a.name, a.header.empty() ? a.name : a.header, shown(a.name), true);
	const std::string fresh = json::write(roll);
	submit([this, names, fresh] {
		hiddenColumnsM_ = names;
		freshColumnsM_ = fresh;
	});
}

} // namespace chimera::vm
