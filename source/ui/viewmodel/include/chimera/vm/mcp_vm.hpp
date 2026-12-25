#pragma once
/* Chimera's MCP server in the window (Tools > MCP Server..., docs/mcp-server.md):
 * a person starts it, allows the agent to make changes or not, and reads what it
 * did. The server is the engine's; the machine's thread runs the agent's calls
 * between frames (SessionViewModel), and the ones only the window can answer -
 * the movie as TAStudio holds it, its branches and markers, saving, closing,
 * Lua, making a project - come here.
 * Every change goes through the calls TAStudio itself uses, so it shows in the
 * piano roll and is a step of its undo history. */

#include <cstdint>
#include <deque>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "chimera/vm/branches_vm.hpp"
#include "chimera/vm/host_input_vm.hpp"
#include "chimera/vm/json.hpp"
#include "chimera/vm/lua_console_vm.hpp"
#include "chimera/vm/new_project_vm.hpp"
#include "chimera/vm/piano_roll_vm.hpp"
#include "chimera/vm/script_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "chimera/vm/view_model.hpp"

namespace chimera::vm {

class McpViewModel : public ViewModel
{
public:
	McpViewModel(Dispatcher &dispatcher, SessionViewModel &session, PianoRollViewModel &roll, BranchesViewModel &branches);

	/* what only the window's program knows, given by it: server_info's answer
	 * (this build, its folders), and the folder a project saved by a relative
	 * path goes in (the Movies folder) */
	std::function<std::string()> serverInfo;
	std::function<std::string()> projectsFolder;
	/* the windows the agent's Lua runs in and its projects are made by, when
	 * the program has them; and the Lua Console shown, as a person opens it,
	 * so the agent's Lua is seen where it runs */
	LuaConsoleViewModel *lua = nullptr;
	NewProjectViewModel *newProject = nullptr;
	std::function<void()> showLuaConsole;
	/* screenshot with layers "with_lua" (issue 571): the picture as the
	 * window shows it, answered to this call by the window's program; none
	 * where no window is shown */
	std::function<void(uint64_t)> shownPicture;
	/* where draw's shapes go (issue 731): over what Lua scripts draw */
	GuiOverlayViewModel *overlay = nullptr;
	/* host keyboard and pointer state for Lua's input library (issue 876) */
	HostInputViewModel *hostInput = nullptr;

	/* "stopped", "waiting" (no agent connected) or "connected" */
	Property<std::string> state{"stopped"};
	/* what the window says it is doing */
	Property<std::string> stateText{"Stopped."};
	/* the tick box: the agent may make changes; remembered, applied at every start */
	Property<bool> allowChanges{false};
	/* what the tick box shows: started, what the engine allows (the command line's
	 * --mcp-allow-changes is not remembered); stopped, what the next start applies */
	Property<bool> allowedNow{false};
	/* whether the server is started, for the title bar and the menu's icon */
	Property<bool> started{false};
	/* the command that sets an agent up (Claude Code's), with the program it starts */
	Property<std::string> setupCommand;
	/* the log, one line a call, the last 5000 */
	Property<std::string> log;
	/* the line under the log */
	Property<std::string> note;
	/* the tools a person turned off (issue 732), by name, separated by commas;
	 * remembered, and applied at once, started or not. The agent is not shown
	 * them, and a call of one is refused. The off list is what is kept, so a
	 * tool a later Chimera adds is on until it is turned off. */
	Property<std::string> toolsOff;
	/* how many of the tools are on, for the line beside Choose Tools... */
	Property<std::string> toolsText;

	/* the answer to a call the engine handed the window: the tool's name, its
	 * arguments as JSON; `answer` is given the text and whether it is a refusal,
	 * or null is returned for one answered later (a seek, advance_until,
	 * capture_series) */
	void host(uint64_t id, const std::string &tool, const std::string &arguments);

private:
	/* the list of tools to tick (issue 732): a row a group, then a row each of
	 * its tools */
	struct ToolRow
	{
		std::string kind; /* "group" or "tool" */
		std::string name; /* the group's id ("memory") or the tool's name */
		std::string label;
		bool changes = false; /* a tool refused unless changes are allowed */
		bool on = true;       /* a group's: every one of its tools is on */
		bool partly = false;  /* a group's: some of its tools are on, not all */
	};
	class ToolRows : public RowModel
	{
	public:
		explicit ToolRows(McpViewModel &vm) : vm_(vm) {}
		int64_t rowCount() const override { return static_cast<int64_t>(vm_.tools_.size()); }
		int32_t columnCount() const override { return 6; }
		std::string columnName(int32_t column) const override;
		Value cell(int64_t row, int32_t column) const override;

	private:
		McpViewModel &vm_;
	};
	std::vector<ToolRow> tools_;
	ToolRows toolRows_{*this};
	Connection toolsWatch_;
	/* the off list given to the engine, and the rows and the count read back */
	void readTools();
	/* the areas' names and the count again, in the language now */
	void relabelTools();
	size_t toolsOn_ = 0, toolsAll_ = 0;
	/* the tools of the off list as it is now, names it does not know kept */
	std::set<std::string> offNow() const;
	/* these tools turned on or off */
	void turn(const std::vector<std::string> &names, bool on);

	SessionViewModel &session_;
	PianoRollViewModel &roll_;
	BranchesViewModel &branches_;
	std::deque<std::string> lines_;
	uint64_t logRead_ = 0;
	Connection allowWatch_;
	void refresh();
	std::string startError_;
	void answerAfter(std::function<void()> then);
	RowModel *rowsOf(ViewModel &vm, const std::string &name);
	/* the tools of other windows': create_project, lua_functions, run_lua, lua_script */
	void createProject(uint64_t id, const json::Json &arguments);
	void luaTool(const std::string &tool, const json::Json &arguments, const std::function<void(const std::string &, bool)> &answer);
	/* draw (issue 731): the shapes the engine checked, kept until cleared or
	 * for the frame they were drawn on, and given to the overlay */
	std::vector<std::string> agentKept_, agentFrame_;
	int64_t agentFrameAt_ = -1;
	Connection agentFrameWatch_;
	std::string draw(const json::Json &step);
	void showAgentShapes();
	bool wasConnected_ = false;
};

} // namespace chimera::vm
