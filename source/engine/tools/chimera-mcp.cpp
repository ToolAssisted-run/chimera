/* chimera-mcp - the program an AI agent's program starts to use Chimera
 * (docs/mcp-server.md).
 *
 * It speaks MCP, the Model Context Protocol, over its standard input and
 * output: one line of JSON in, one line out. It runs no machine itself. Every
 * tool call is passed to the Chimera the same user has running, over a pipe
 * that is local to the machine (source/engine/source/local_pipe.hpp), and the
 * answer is passed back. No socket is opened and nothing leaves the machine.
 *
 * When no Chimera is running, or its server is not started (Tools > MCP
 * Server...), the tools are still listed and a call answers with a sentence
 * saying how to start it. So the agent's program does not need restarting
 * when Chimera is.
 *
 *   chimera-mcp            serve the agent's program until its input ends
 *   chimera-mcp --tools    print the tools, one "name<TAB>description" a line
 *
 * Without a window. Given a cores folder, chimera-mcp reaches no Chimera at
 * all: it opens a machine of its own for the agent, inside this process
 * (source/engine/source/mcp_local.hpp), with tools to open a game or a
 * project and to save what was made:
 *
 *   chimera-mcp --cores <dir> --work <dir> [--files <dir>]... [--gpu] [--history <MiB>]
 *               [--timeout <ms>] [--stall-timeout <ms>] [--heartbeat <ms>]
 *
 *   --cores          the folder of core packages; nothing else is read as a core
 *   --work           the one folder anything is written in; it may be read from too
 *   --files          a folder games, projects, movies and firmware may be read from;
 *                    repeatable
 *   --gpu            ask for the GPU bridge, for a core that draws on the card
 *   --history        the memory, in MiB, for the saved states that make going back
 *                    cheap (256 when not given)
 *   --timeout        optional default per-request time limit in ms (0 = off; env CHIMERA_MCP_REQUEST_TIMEOUT)
 *   --stall-timeout  optional frame-stall watchdog limit in ms (0 = off; env CHIMERA_MCP_STALL_TIMEOUT)
 *   --heartbeat      optional stderr progress line interval in ms (0 = off; env CHIMERA_MCP_HEARTBEAT)
 *
 * Standard output carries the protocol and nothing else; anything for a
 * person goes to standard error.
 */

#include "../source/mcp.hpp"
#include "../source/mcp_local.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <thread>
#include <memory>
#include <mutex>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

int main(int argc, char **argv)
{
	if (argc > 1 && std::strcmp(argv[1], "--version") == 0)
	{
		/* the build, and how many tools it offers with a window */
		size_t count = 0, window = 0;
		const chimera::McpTool *tools = chimera::mcpTools(count);
		for (size_t i = 0; i < count; i++) window += tools[i].local ? 0 : 1;
		std::printf("chimera-mcp %s: %zu tools with a window\n", CE_BUILD_COMMIT, window);
		return 0;
	}
	if (argc > 1 && std::strcmp(argv[1], "--tools") == 0)
	{
		size_t count = 0;
		const chimera::McpTool *tools = chimera::mcpTools(count);
		for (size_t i = 0; i < count; i++)
		{
			std::printf("%s\t%s%s%s\n", tools[i].name, tools[i].changes ? "[changes] " : "",
				tools[i].local ? "[without a window] " : "", tools[i].description);
		}
		return 0;
	}
	/* with a cores folder: no window, a machine of this program's own */
	auto parseNonNegMs = [](const char *text, int64_t &out) -> bool {
		if (text == nullptr || text[0] == '\0') return false;
		char *end = nullptr;
		const long long v = std::strtoll(text, &end, 10);
		if (end == text || *end != '\0' || v < 0) return false;
		out = static_cast<int64_t>(v);
		return true;
	};
	chimera::McpLocalOptions local;
	if (const char *env = std::getenv("CHIMERA_MCP_REQUEST_TIMEOUT"); env != nullptr && env[0] != '\0' && !parseNonNegMs(env, local.requestTimeoutMs))
		std::fprintf(stderr, "chimera-mcp: ignoring invalid CHIMERA_MCP_REQUEST_TIMEOUT='%s'\n", env);
	if (const char *env = std::getenv("CHIMERA_MCP_STALL_TIMEOUT"); env != nullptr && env[0] != '\0' && !parseNonNegMs(env, local.stallTimeoutMs))
		std::fprintf(stderr, "chimera-mcp: ignoring invalid CHIMERA_MCP_STALL_TIMEOUT='%s'\n", env);
	if (const char *env = std::getenv("CHIMERA_MCP_HEARTBEAT"); env != nullptr && env[0] != '\0' && !parseNonNegMs(env, local.heartbeatMs))
		std::fprintf(stderr, "chimera-mcp: ignoring invalid CHIMERA_MCP_HEARTBEAT='%s'\n", env);
	bool usage = false;
	for (int i = 1; i < argc; i++)
	{
		const std::string arg = argv[i];
		if (arg == "--cores" && i + 1 < argc) local.coresDir = argv[++i];
		else if (arg == "--work" && i + 1 < argc) local.workDir = argv[++i];
		else if (arg == "--files" && i + 1 < argc) local.fileDirs.emplace_back(argv[++i]);
		else if (arg == "--history" && i + 1 < argc) local.historyMiB = std::atoll(argv[++i]);
		else if (arg == "--timeout" && i + 1 < argc) usage = usage || !parseNonNegMs(argv[++i], local.requestTimeoutMs);
		else if (arg == "--stall-timeout" && i + 1 < argc) usage = usage || !parseNonNegMs(argv[++i], local.stallTimeoutMs);
		else if (arg == "--heartbeat" && i + 1 < argc) usage = usage || !parseNonNegMs(argv[++i], local.heartbeatMs);
		else if (arg == "--gpu") local.gpu = true;
		else usage = true;
	}
	const bool windowless = !local.coresDir.empty();
	if (usage || (argc > 1 && (!windowless || local.workDir.empty() || local.historyMiB < 1)))
	{
		std::fprintf(stderr, "usage: chimera-mcp            (started by an agent's program; talks MCP on standard input and output,\n"
			"                              and works on the project open in a running Chimera)\n"
			"       chimera-mcp --cores <dir> --work <dir> [--files <dir>]... [--gpu] [--history <MiB>]\n"
			"                   [--timeout <ms>] [--stall-timeout <ms>] [--heartbeat <ms>]\n"
			"                              (no window: opens a machine of its own; writes only inside --work)\n"
			"       chimera-mcp --tools    (print the tools)\n"
			"       chimera-mcp --version  (print the build)\n");
		return 2;
	}

#ifdef _WIN32
	/* a line ends with '\n' alone: no translation in either direction */
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(_fileno(stdout), _O_BINARY);
#endif
	/* Standard output carries the protocol and nothing else. A core prints to
	 * its own standard output, which miniBox writes to this process's, and
	 * without a window the core runs in this process: a line of its went into
	 * the agent's stream (engine analysis, 2026-10-18). So the protocol keeps
	 * a copy of the descriptor for itself, and standard output becomes
	 * standard error for everything else. */
	std::fflush(stdout);
#ifdef _WIN32
	const int protocolFd = _dup(_fileno(stdout));
	FILE *protocol = protocolFd >= 0 ? _fdopen(protocolFd, "wb") : nullptr;
	if (protocol != nullptr) _dup2(_fileno(stderr), _fileno(stdout));
#else
	const int protocolFd = dup(fileno(stdout));
	FILE *protocol = protocolFd >= 0 ? fdopen(protocolFd, "w") : nullptr;
	if (protocol != nullptr) dup2(fileno(stderr), fileno(stdout));
#endif
	if (protocol == nullptr) protocol = stdout;

	chimera::McpLink link;
	{
		/* where this program is, as the window shows it (issue 571) */
		std::error_code ec;
		const std::filesystem::path self = std::filesystem::absolute(argv[0], ec);
		if (!ec) link.setProgramPath(self.lexically_normal().string());
	}
	/* Without a window the machine is this process's own, managed by
	 * McpLocalHost: single machine thread, optional request timeout and
	 * frame-stall watchdog, stderr heartbeats, mid-call cancellation, and
	 * immediate busy status (issue 897). */
	std::unique_ptr<chimera::McpLocalHost> localHost;
	if (windowless)
	{
		chimera::mcpSetLocal(true);
		localHost = std::make_unique<chimera::McpLocalHost>(local);
	}
	const chimera::McpRunner run = [&](const std::string &tool, const std::string &arguments, const std::atomic<bool> &cancelled)
	{
		if (!windowless) return link.call(tool, arguments, &cancelled);
		return localHost->call(tool, arguments, cancelled);
	};

	/* the window's tools listed while it is reached, and a window of another
	 * build said at initialize (issue 571) */
	std::string client;
	if (!windowless)
		chimera::mcpSetWindowListing([&link] { return link.windowTools(); }, [&link, &client] {
			link.setClient(client);
			std::string warning = link.greet();
			/* at initialize the agent's program has listed nothing yet, so
			 * there is no change to tell it of: it lists the window's tools
			 * next. Told, it heard of a change before it had even said it was
			 * ready, on every connection to a window with tools turned off
			 * (issue 732). */
			link.takeToolsChanged();
			return warning;
		});
	/* One line out at a time, from whichever call's thread ends; a window
	 * reached with other tools than were listed: the agent's program asks
	 * again. */
	const auto write = [&](const std::string &reply)
	{
		std::fwrite(reply.data(), 1, reply.size(), protocol);
		std::fputc('\n', protocol);
		if (!windowless && link.takeToolsChanged())
			std::fputs("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/tools/list_changed\"}\n", protocol);
		std::fflush(protocol);
	};
	{
		/* every call on a thread of its own: a slow one holds up no other line (issue 693) */
		chimera::McpServer server(run, write, &client);
		if (windowless)
			server.setProgressMessage([&localHost](const std::string &tool, long long seconds) {
				return localHost->progressMessage(tool, seconds);
			});
		/* a person turned tools on or off in the window while it is reached:
		 * the agent's program is told at once (issue 732) */
		if (!windowless)
			link.onToolsChanged([&] {
				if (link.takeToolsChanged()) server.send("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/tools/list_changed\"}");
			});
		std::string line;
		while (std::getline(std::cin, line))
		{
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (line.empty()) continue;
			server.line(line);
			link.setClient(client);
		}
		link.onToolsChanged(nullptr);
		/* the input ended: the calls still running are given 10 seconds
		 * and their answers written, then cancelled, so Chimera stops or
		 * lets go of them (issue 808) */
	}
	if (localHost != nullptr && localHost->isWedged())
	{
		std::fflush(protocol);
		std::fflush(stderr);
		std::_Exit(1);
	}
	localHost.reset();
	return 0;
}
