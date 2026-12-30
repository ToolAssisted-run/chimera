/* test_mcp.cpp - the MCP server's parts that need no machine
 * (docs/mcp-server.md): the local pipe, the protocol an agent's program
 * speaks, and the way a call travels from chimera-mcp to a running Chimera
 * and back. The tools that read a machine are tested with the synthetic core
 * by tests/synth/run-witness.sh.
 */

#include "../source/mcp.hpp"
#include "../source/mcp_local.hpp"
#include "chimera/engine.h"
#include "cJSON.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <thread>

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace
{

using chimera::PipeEvent;

/* Waits until the pipe gives something other than Nothing, or two seconds. */
template <typename Pipe>
PipeEvent next(Pipe &pipe, std::string &line)
{
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	while (std::chrono::steady_clock::now() < until)
	{
		const PipeEvent event = pipe.wait(20, line);
		if (event != PipeEvent::Nothing) return event;
	}
	return PipeEvent::Nothing;
}

bool has(const std::string &text, const char *part) { return text.find(part) != std::string::npos; }

void thePipe()
{
	std::string error, line;
	chimera::PipeClient client;
	/* nobody serves yet: a client is told so */
	assert(!client.connect(error));
	assert(has(error, "not started"));

	chimera::PipeServer server;
	assert(server.open(error));
	/* one server at a time */
	{
		chimera::PipeServer second;
		std::string secondError;
		assert(!second.open(secondError));
		assert(has(secondError, "already has its MCP server started"));
	}

	/* nothing happens while nobody is there */
	assert(server.wait(30, line) == PipeEvent::Nothing);

	assert(client.connect(error));
	assert(client.send("first line"));
	assert(next(server, line) == PipeEvent::Connected);
	assert(next(server, line) == PipeEvent::Line && line == "first line");
	/* one client at a time */
	{
		chimera::PipeClient second;
		std::string secondError;
		assert(!second.connect(secondError));
		assert(has(secondError, "another agent"));
	}
	/* both ways, several lines in one go, and a long one */
	assert(server.send("answer one"));
	assert(server.send("answer two"));
	assert(next(client, line) == PipeEvent::Line && line == "answer one");
	assert(next(client, line) == PipeEvent::Line && line == "answer two");
	const std::string big(200000, 'x');
	std::thread writer([&] { assert(client.send(big)); });
	std::string got;
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (got.empty() && std::chrono::steady_clock::now() < until)
	{
		if (server.wait(20, line) == PipeEvent::Line) got = line;
	}
	writer.join();
	assert(got == big);

	/* the client leaves: the server is told, and takes the next one */
	client.close();
	assert(next(server, line) == PipeEvent::Disconnected);
	assert(!server.send("to nobody"));
	assert(client.connect(error));
	assert(client.send("again"));
	assert(next(server, line) == PipeEvent::Connected);
	assert(next(server, line) == PipeEvent::Line && line == "again");
	assert(server.send("welcome back"));
	assert(next(client, line) == PipeEvent::Line && line == "welcome back");

	/* the server leaves: the client is told, and cannot connect again */
	server.close();
	assert(next(client, line) == PipeEvent::Disconnected);
	client.close();
	assert(!client.connect(error));
	assert(has(error, "not started"));

#ifndef _WIN32
	/* Each end picks its folder from its own environment. A server started
	 * without XDG_RUNTIME_DIR, and a client given one (or the other way round),
	 * still meet. */
	{
		const char *had = std::getenv("XDG_RUNTIME_DIR");
		const std::string kept = had != nullptr ? had : "";
		unsetenv("XDG_RUNTIME_DIR");
		chimera::PipeServer elsewhere;
		assert(elsewhere.open(error));
		setenv("XDG_RUNTIME_DIR", "/nonexistent-runtime-dir", 1);
		chimera::PipeClient looking;
		assert(looking.connect(error));
		assert(looking.send("found"));
		assert(next(elsewhere, line) == PipeEvent::Connected);
		assert(next(elsewhere, line) == PipeEvent::Line && line == "found");
		looking.close();
		elsewhere.close();
		if (had != nullptr) setenv("XDG_RUNTIME_DIR", kept.c_str(), 1);
		else unsetenv("XDG_RUNTIME_DIR");
	}
#endif
}

/* The reply to one line, parsed. The caller deletes it. */
cJSON *reply(const std::string &line, const chimera::McpExecutor &execute, std::string *client = nullptr)
{
	const std::string out = chimera::mcpHandleLine(line, execute, client);
	assert(!out.empty());
	assert(out.find('\n') == std::string::npos); /* one line */
	cJSON *parsed = cJSON_Parse(out.c_str());
	assert(parsed != nullptr);
	assert(std::strcmp(cJSON_GetObjectItemCaseSensitive(parsed, "jsonrpc")->valuestring, "2.0") == 0);
	return parsed;
}

void theProtocol()
{
	std::string seenTool, seenArguments;
	const chimera::McpExecutor execute = [&](const std::string &tool, const std::string &arguments)
	{
		seenTool = tool;
		seenArguments = arguments;
		chimera::McpResult result;
		result.content = chimera::mcpTextContent("ran " + tool);
		return result;
	};

	/* the introduction: the version asked for is given when it is known, the
	 * agent's program is named, and the server says it has tools */
	std::string client;
	cJSON *r = reply("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2024-11-05\","
		"\"capabilities\":{},\"clientInfo\":{\"name\":\"Test Agent\",\"version\":\"3.1\"}}}", execute, &client);
	const cJSON *result = cJSON_GetObjectItemCaseSensitive(r, "result");
	assert(cJSON_GetObjectItemCaseSensitive(r, "id")->valuedouble == 1);
	assert(std::strcmp(cJSON_GetObjectItemCaseSensitive(result, "protocolVersion")->valuestring, "2024-11-05") == 0);
	assert(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(result, "capabilities"), "tools") != nullptr);
	assert(std::strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(result, "serverInfo"), "name")->valuestring, "chimera") == 0);
	assert(client == "Test Agent 3.1");
	cJSON_Delete(r);
	/* a version this server does not know gets the newest it does */
	r = reply("{\"jsonrpc\":\"2.0\",\"id\":\"a\",\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"1999-01-01\"}}", execute);
	assert(std::strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r, "result"), "protocolVersion")->valuestring, "2025-06-18") == 0);
	/* an id that is text comes back as text */
	assert(std::strcmp(cJSON_GetObjectItemCaseSensitive(r, "id")->valuestring, "a") == 0);
	cJSON_Delete(r);

	/* a notification is not answered */
	assert(chimera::mcpHandleLine("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}", execute, nullptr).empty());
	r = reply("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"ping\"}", execute);
	assert(cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(r, "result")));
	cJSON_Delete(r);

	/* the list: every tool with a name, a description and a schema that is
	 * JSON, and the listed tools are the ones the table has */
	r = reply("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/list\"}", execute);
	const cJSON *tools = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r, "result"), "tools");
	size_t count = 0;
	const chimera::McpTool *table = chimera::mcpTools(count);
	/* listed here: every tool but those for where there is no window, in the table's order */
	std::vector<size_t> windowed, windowless;
	for (size_t i = 0; i < count; i++)
	{
		if (!table[i].local) windowed.push_back(i);
		if (!table[i].window) windowless.push_back(i);
		assert(!(table[i].local && table[i].window));
	}
	assert(!windowed.empty() && windowed.size() < count && windowless.size() < count);
	assert(cJSON_GetArraySize(tools) == static_cast<int>(windowed.size()));
	for (size_t n = 0; n < windowed.size(); n++)
	{
		const size_t i = windowed[n];
		const cJSON *tool = cJSON_GetArrayItem(tools, static_cast<int>(n));
		assert(std::strcmp(cJSON_GetObjectItemCaseSensitive(tool, "name")->valuestring, table[i].name) == 0);
		assert(std::strlen(cJSON_GetObjectItemCaseSensitive(tool, "description")->valuestring) > 20);
		const cJSON *schema = cJSON_GetObjectItemCaseSensitive(tool, "inputSchema");
		assert(cJSON_IsObject(schema));
		assert(std::strcmp(cJSON_GetObjectItemCaseSensitive(schema, "type")->valuestring, "object") == 0);
		const cJSON *readOnly = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(tool, "annotations"), "readOnlyHint");
		assert(cJSON_IsBool(readOnly) && (cJSON_IsTrue(readOnly) != 0) == !table[i].changes);
		assert(chimera::mcpFindTool(table[i].name) == &table[i]);
	}
	cJSON_Delete(r);

	/* a tool for where there is no window does not exist here, and nothing is run */
	seenTool.clear();
	r = reply("{\"jsonrpc\":\"2.0\",\"id\":30,\"method\":\"tools/call\",\"params\":{\"name\":\"open_game\",\"arguments\":{}}}", execute);
	assert(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r, "error"), "code")->valuedouble == -32602);
	assert(seenTool.empty());
	cJSON_Delete(r);
	/* with no window, every tool but the window's is listed (each with a schema that is JSON) and reaches the executor */
	chimera::mcpSetLocal(true);
	r = reply("{\"jsonrpc\":\"2.0\",\"id\":31,\"method\":\"tools/list\"}", execute);
	const cJSON *all = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r, "result"), "tools");
	assert(cJSON_GetArraySize(all) == static_cast<int>(windowless.size()));
	for (size_t n = 0; n < windowless.size(); n++)
	{
		const cJSON *tool = cJSON_GetArrayItem(all, static_cast<int>(n));
		assert(std::strcmp(cJSON_GetObjectItemCaseSensitive(tool, "name")->valuestring, table[windowless[n]].name) == 0);
		assert(cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(tool, "inputSchema")));
	}
	cJSON_Delete(r);
	r = reply("{\"jsonrpc\":\"2.0\",\"id\":32,\"method\":\"tools/call\",\"params\":{\"name\":\"open_game\",\"arguments\":{}}}", execute);
	assert(seenTool == "open_game");
	cJSON_Delete(r);
	/* and a tool for a window does not exist there (issue 355: resume, close_tastudio) */
	seenTool.clear();
	r = reply("{\"jsonrpc\":\"2.0\",\"id\":33,\"method\":\"tools/call\",\"params\":{\"name\":\"resume\",\"arguments\":{}}}", execute);
	assert(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r, "error"), "code")->valuedouble == -32602);
	assert(seenTool.empty());
	cJSON_Delete(r);
	chimera::mcpSetLocal(false);

	/* a call reaches the executor with its arguments, and its answer comes back */
	r = reply("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"read_memory\","
		"\"arguments\":{\"domain\":\"RAM\",\"address\":16}}}", execute);
	assert(seenTool == "read_memory");
	assert(has(seenArguments, "\"domain\":\"RAM\"") && has(seenArguments, "\"address\":16"));
	result = cJSON_GetObjectItemCaseSensitive(r, "result");
	assert(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(result, "isError")));
	const cJSON *first = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(result, "content"), 0);
	assert(std::strcmp(cJSON_GetObjectItemCaseSensitive(first, "text")->valuestring, "ran read_memory") == 0);
	cJSON_Delete(r);
	/* no arguments is an empty object */
	r = reply("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"status\"}}", execute);
	assert(seenTool == "status" && seenArguments == "{}");
	cJSON_Delete(r);

	/* what is wrong is said, and never reaches the executor */
	seenTool.clear();
	r = reply("{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"tools/call\",\"params\":{\"name\":\"no_such_tool\"}}", execute);
	assert(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r, "error"), "code")->valuedouble == -32602);
	cJSON_Delete(r);
	r = reply("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"resources/list\"}", execute);
	assert(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r, "error"), "code")->valuedouble == -32601);
	cJSON_Delete(r);
	r = reply("this is not JSON", execute);
	assert(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r, "error"), "code")->valuedouble == -32700);
	cJSON_Delete(r);
	assert(seenTool.empty());
}

/* The first text of a result, which for the engine's tools is JSON. */
std::string textOf(const chimera::McpResult &result)
{
	cJSON *content = cJSON_Parse(result.content.c_str());
	const cJSON *text = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(content, 0), "text");
	std::string out = cJSON_IsString(text) ? text->valuestring : "";
	cJSON_Delete(content);
	return out;
}

/* Calls a tool from another thread, as chimera-mcp would, while this thread
 * is the running Chimera: it services the server until the call has come
 * back. `answerHost`, when not null, is the answer given to a call the engine
 * hands to the frontend. */
chimera::McpResult callThroughServer(chimera::McpLink &link, const char *tool, const char *arguments,
	const char *answerHost = nullptr, std::string *hostTool = nullptr, bool refuseToKeep = false)
{
	chimera::McpResult result;
	std::atomic<bool> done{ false };
	std::thread agent([&] { result = link.call(tool, arguments); done = true; });
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!done.load() && std::chrono::steady_clock::now() < until)
	{
		uint64_t id = 0;
		const char *name = nullptr, *args = nullptr;
		if (ce_mcp_pending() != 0 && ce_mcp_service(nullptr, nullptr, "{\"project\":\"the test\"}", &id, &name, &args) != 0)
		{
			if (hostTool != nullptr) *hostTool += std::string(hostTool->empty() ? "" : " | ") + name + " " + args;
			if (std::strcmp(name, "keep_work") == 0) ce_mcp_answer(nullptr, id, refuseToKeep ? "the disk is full" : "branch 3", refuseToKeep ? 1 : 0);
			else ce_mcp_answer(nullptr, id, answerHost != nullptr ? answerHost : "", 0);
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	agent.join();
	assert(done.load());
	return result;
}

/* The tools that change something: refused until a person allows changes;
 * before the first of them the frontend is asked to keep the work as it was,
 * and only a good answer lets the change through. Called with the server
 * started and changes allowed. */
void theChanges(chimera::McpLink &link)
{
	const char *error = nullptr;
	ce_mcp_stop();
	assert(ce_mcp_start(&error) == 1);

	/* not allowed: the call is refused with the way to allow it, and the
	 * frontend is never asked anything */
	std::string hostTool;
	chimera::McpResult result = callThroughServer(link, "add_marker", "{\"frame\":3,\"text\":\"x\"}", "{}", &hostTool);
	assert(result.isError && has(textOf(result), "Allow the agent to make changes"));
	assert(hostTool.empty());
	result = callThroughServer(link, "write_memory", "{\"domain\":\"RAM\",\"address\":0,\"values\":[1]}", "{}", &hostTool);
	assert(result.isError && has(textOf(result), "Allow the agent to make changes"));
	assert(hostTool.empty());

	/* allowed: the first change is preceded by "keep the work", once */
	ce_mcp_allow_changes(1);
	result = callThroughServer(link, "add_marker", "{\"frame\":3,\"text\":\"x\"}", "{\"frame\":3}", &hostTool);
	assert(hostTool == "keep_work {} | add_marker {\"frame\":3,\"text\":\"x\"}");
	assert(!result.isError && textOf(result) == "{\"frame\":3}");
	hostTool.clear();
	result = callThroughServer(link, "undo", "{}", "{\"undone\":true}", &hostTool);
	assert(hostTool == "undo {}");
	assert(!result.isError);
	/* looking never asks for the work to be kept */
	hostTool.clear();
	result = callThroughServer(link, "list_markers", "{}", "{\"markers\":[]}", &hostTool);
	assert(hostTool == "list_markers {}");
	/* a change the engine makes itself goes the same way; with no machine it
	 * is then refused for that reason */
	result = callThroughServer(link, "write_memory", "{\"domain\":\"RAM\",\"address\":0,\"values\":[1]}");
	assert(result.isError && has(textOf(result), "No project is open"));
	bool sawKept = false;
	for (uint64_t i = 0; i < ce_mcp_log_total(); i++)
	{
		if (has(ce_mcp_log_line(i), "the work as it was has been kept: branch 3")) sawKept = true;
	}
	assert(sawKept);

	/* a new start asks again; when the work cannot be kept, nothing is
	 * changed, now or for the rest of that start */
	ce_mcp_stop();
	assert(ce_mcp_start(&error) == 1);
	ce_mcp_allow_changes(1);
	hostTool.clear();
	result = callThroughServer(link, "add_marker", "{\"frame\":3}", "{}", &hostTool, true);
	assert(hostTool == "keep_work {}");
	assert(result.isError && has(textOf(result), "Nothing was changed") && has(textOf(result), "the disk is full"));
	hostTool.clear();
	result = callThroughServer(link, "set_input", "{\"frame\":0,\"entries\":[\"|.|\"]}", "{}", &hostTool, true);
	assert(hostTool.empty());
	assert(result.isError && has(textOf(result), "Nothing was changed"));
	/* looking still works */
	result = callThroughServer(link, "status", "{}");
	assert(!result.isError);
	ce_mcp_allow_changes(1);
}

void theServer()
{
	chimera::McpLink link;
	link.setClient("Test Agent 3.1");

	/* not started: the call says how to start it, and nothing hangs */
	chimera::McpResult result = link.call("status", "{}");
	assert(result.isError && has(textOf(result), "not started") && has(textOf(result), "Tools > MCP Server..."));
	assert(ce_mcp_state() == CE_MCP_STOPPED);
	assert(ce_mcp_pending() == 0);

	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	assert(ce_mcp_start(&error) == 1); /* starting what is started is fine */
	assert(ce_mcp_state() == CE_MCP_WAITING);
	assert(std::strlen(ce_mcp_endpoint()) > 0);
	assert(ce_mcp_changes_allowed() == 0);

	/* a tool the engine answers itself, with no machine open: status says so
	 * and carries what the frontend told it */
	result = callThroughServer(link, "status", "{}");
	assert(!result.isError);
	assert(has(textOf(result), "\"machine_open\":false"));
	assert(has(textOf(result), "\"project\":\"the test\""));
	assert(has(textOf(result), "\"changes_allowed\":false"));
	assert(ce_mcp_state() == CE_MCP_CONNECTED);
	assert(std::strcmp(ce_mcp_client(), "Test Agent 3.1") == 0);

	/* a tool that needs a machine is refused with a sentence, not a crash */
	result = callThroughServer(link, "read_memory", "{\"domain\":\"RAM\",\"address\":0}");
	assert(result.isError && has(textOf(result), "No project is open"));

	/* the same for a search: there is no memory to search */
	result = callThroughServer(link, "search_start", "{\"domain\":\"RAM\"}");
	assert(result.isError && has(textOf(result), "No project is open"));
	result = callThroughServer(link, "search_filter", "{\"op\":\"equal\"}");
	assert(result.isError && has(textOf(result), "No project is open"));

	/* a tool only the frontend can run is handed to it, and its answer is
	 * what the agent gets */
	std::string hostTool;
	result = callThroughServer(link, "list_markers", "{}", "{\"markers\":[]}", &hostTool);
	assert(hostTool == "list_markers {}");
	assert(!result.isError && textOf(result) == "{\"markers\":[]}");

	/* allowing changes is remembered until the next start, and logged */
	ce_mcp_allow_changes(1);
	assert(ce_mcp_changes_allowed() == 1);
	result = callThroughServer(link, "status", "{}");
	assert(has(textOf(result), "\"changes_allowed\":true"));

	/* the log has a line for the start, the connection and each call */
	const uint64_t lines = ce_mcp_log_total();
	assert(lines >= 7);
	bool sawCall = false, sawRefusal = false, sawStart = false;
	for (uint64_t i = 0; i < lines; i++)
	{
		const std::string text = ce_mcp_log_line(i);
		assert(!text.empty());
		if (has(text, "list_markers {}") && has(text, "ms)")) sawCall = true;
		if (has(text, "read_memory") && has(text, "REFUSED")) sawRefusal = true;
		if (has(text, "the server was started")) sawStart = true;
	}
	assert(sawCall && sawRefusal && sawStart);
	assert(std::strlen(ce_mcp_log_line(lines + 5)) == 0);

	theChanges(link);

	/* a server given a name serves on a pipe of that name. (The name is the
	 * process's, so the link in this same process follows it; that two
	 * programs with different names do not meet is what a pipe's name is.) */
	ce_mcp_stop();
	const std::string unnamed = ce_mcp_endpoint();
	ce_mcp_name("else where");
	assert(ce_mcp_start(&error) == 1);
	assert(std::string(ce_mcp_endpoint()) == unnamed + "-else_where");
	result = callThroughServer(link, "status", "{}");
	assert(!result.isError);
	ce_mcp_stop();
	ce_mcp_name(nullptr);
	assert(ce_mcp_start(&error) == 1);
	assert(std::string(ce_mcp_endpoint()) == unnamed);

	/* stopped: the agent is told, and a new start begins with changes off */
	ce_mcp_stop();
	assert(ce_mcp_state() == CE_MCP_STOPPED);
	result = link.call("status", "{}");
	assert(result.isError && has(textOf(result), "Tools > MCP Server..."));
	assert(ce_mcp_start(&error) == 1);
	assert(ce_mcp_changes_allowed() == 0);
	/* the same link finds the new server by itself */
	result = callThroughServer(link, "status", "{}");
	assert(!result.isError && has(textOf(result), "\"changes_allowed\":false"));
	ce_mcp_stop();
}

/* chimera-mcp and the window say their builds to each other (issue 571): an
 * agent whose chimera-mcp is from another build is told so in every answer,
 * with the tools one side has and the other not, and which chimera-mcp to
 * use instead. */
void theBuilds()
{
	/* from this build: no warning, and the window knows its build */
	ce_mcp_program("/opt/chimera/bin/chimera-mcp");
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	{
		chimera::McpLink link;
		link.setClient("Test Agent 3.1");
		link.setProgramPath("/home/someone/chimera/bin/chimera-mcp");
		chimera::McpResult result = callThroughServer(link, "status", "{}");
		assert(!result.isError && !has(result.content, "WARNING"));
		assert(std::string(ce_mcp_client_build()) == CE_BUILD_COMMIT);
		/* Tools > MCP Server... says where it is and that it is this build (issue 571) */
		assert(std::string(ce_mcp_client_program()) == "/home/someone/chimera/bin/chimera-mcp" && ce_mcp_client_same_build() == 1);
	}
	ce_mcp_stop();

	/* a chimera-mcp from before builds were said: its greeting names none,
	 * and every answer carries the warning, the window's own chimera-mcp in it */
	assert(ce_mcp_start(&error) == 1);
	chimera::PipeClient old;
	std::string connectError, line;
	assert(old.connect(connectError));
	assert(old.send("{\"hello\":\"Old Agent 1.0\"}"));
	std::string greeting;
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (greeting.empty() && std::chrono::steady_clock::now() < until)
		if (old.wait(20, line) == PipeEvent::Line) greeting = line;
	assert(has(greeting, "\"build\":\"" CE_BUILD_COMMIT "\"") && has(greeting, "\"status\""));
	assert(std::string(ce_mcp_client_build()) == "older" && ce_mcp_client_same_build() == 0 && std::string(ce_mcp_client_program()).empty());
	assert(old.send("{\"id\":1,\"tool\":\"status\",\"arguments\":{}}"));
	std::string answer;
	while (answer.empty() && std::chrono::steady_clock::now() < until)
	{
		uint64_t id = 0;
		const char *name = nullptr, *args = nullptr;
		if (ce_mcp_pending() != 0) ce_mcp_service(nullptr, nullptr, "{}", &id, &name, &args);
		if (old.wait(5, line) == PipeEvent::Line && has(line, "\"id\":1") && has(line, "\"content\"")) answer = line;
	}
	std::printf("an old chimera-mcp is told: %s\n", answer.c_str());
	std::fflush(stdout);
	assert(has(answer, "machine_open") && has(answer, "WARNING") && has(answer, "older than 2026-11-12")
		&& has(answer, "/opt/chimera/bin/chimera-mcp"));
	/* an older pre-2026-11-12 client also reports mismatch info with tools_reported false */
	assert(std::string(ce_mcp_program_path()) == "/opt/chimera/bin/chimera-mcp");
	{
		const std::string mm = ce_mcp_client_mismatch();
		assert(has(mm, "\"tools_reported\":false") && has(mm, "/opt/chimera/bin/chimera-mcp") && has(mm, "\"chimera_mcp_build\":\"older\""));
		assert(has(answer, "chimera_mcp_mismatch"));
	}
	old.close();
	ce_mcp_stop();

	/* A mismatched chimera-mcp that reports its build and tool list (issue 876):
	 * ce_mcp_client_mismatch() and status both list the exact missing and extra
	 * tools plus the matching chimera-mcp path; a matching build reports none. */
	assert(ce_mcp_start(&error) == 1);
	chimera::PipeClient stale;
	std::string connectErr;
	assert(stale.connect(connectErr));
	assert(stale.send("{\"hello\":\"stale-agent\",\"build\":\"oldbuild0001\",\"path\":\"/old/bin/chimera-mcp\","
		"\"tools\":[\"status\",\"controls\",\"future_only_tool\"]}"));
	line.clear();
	auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (!has(line, "\"hello\"") && std::chrono::steady_clock::now() < deadline) stale.wait(20, line);
	assert(has(line, "\"hello\""));
	{
		const std::string mm = ce_mcp_client_mismatch();
		std::printf("a mismatched chimera-mcp reports: %s\n", mm.c_str());
		std::fflush(stdout);
		cJSON *obj = cJSON_Parse(mm.c_str());
		assert(cJSON_IsObject(obj));
		assert(std::string(cJSON_GetObjectItemCaseSensitive(obj, "chimera_mcp_build")->valuestring) == "oldbuild0001");
		assert(std::string(cJSON_GetObjectItemCaseSensitive(obj, "matching_chimera_mcp")->valuestring) == "/opt/chimera/bin/chimera-mcp");
		assert(std::string(cJSON_GetObjectItemCaseSensitive(obj, "connected_chimera_mcp")->valuestring) == "/old/bin/chimera-mcp");
		assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(obj, "tools_reported")));
		const cJSON *missing = cJSON_GetObjectItemCaseSensitive(obj, "missing_tools");
		const cJSON *extra = cJSON_GetObjectItemCaseSensitive(obj, "extra_tools");
		assert(cJSON_IsArray(missing) && cJSON_IsArray(extra));
		auto arrayHas = [](const cJSON *arr, const char *want) {
			const cJSON *item = nullptr;
			cJSON_ArrayForEach(item, arr) if (cJSON_IsString(item) && std::strcmp(item->valuestring, want) == 0) return true;
			return false;
		};
		assert(arrayHas(missing, "get_pixels") && arrayHas(missing, "draw") && arrayHas(missing, "lua_input"));
		assert(!arrayHas(missing, "status") && !arrayHas(missing, "controls"));
		assert(arrayHas(extra, "future_only_tool"));
		cJSON_Delete(obj);
	}
	assert(stale.send("{\"id\":2,\"tool\":\"status\",\"arguments\":{}}"));
	answer.clear();
	deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (answer.empty() && std::chrono::steady_clock::now() < deadline)
	{
		uint64_t id = 0;
		const char *name = nullptr, *args = nullptr;
		if (ce_mcp_pending() != 0) ce_mcp_service(nullptr, nullptr, "{}", &id, &name, &args);
		if (stale.wait(5, line) == PipeEvent::Line && has(line, "\"id\":2") && has(line, "\"content\"")) answer = line;
	}
	assert(has(answer, "chimera_mcp_mismatch") && has(answer, "get_pixels") && has(answer, "lua_input")
		&& has(answer, "/opt/chimera/bin/chimera-mcp"));
	stale.close();
	/* a matching build clears the mismatch and omits chimera_mcp_mismatch from status */
	chimera::PipeClient fresh;
	assert(fresh.connect(connectErr));
	assert(fresh.send(std::string("{\"hello\":\"fresh-agent\",\"build\":\"") + CE_BUILD_COMMIT + "\",\"tools\":[\"status\"]}"));
	line.clear();
	deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (!has(line, "\"hello\"") && std::chrono::steady_clock::now() < deadline) fresh.wait(20, line);
	assert(has(line, "\"hello\"") && std::string(ce_mcp_client_mismatch()).empty());
	assert(fresh.send("{\"id\":3,\"tool\":\"status\",\"arguments\":{}}"));
	answer.clear();
	deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (answer.empty() && std::chrono::steady_clock::now() < deadline)
	{
		uint64_t id = 0;
		const char *name = nullptr, *args = nullptr;
		if (ce_mcp_pending() != 0) ce_mcp_service(nullptr, nullptr, "{}", &id, &name, &args);
		if (fresh.wait(5, line) == PipeEvent::Line && has(line, "\"id\":3") && has(line, "\"content\"")) answer = line;
	}
	assert(has(answer, "machine_open") && !has(answer, "chimera_mcp_mismatch"));
	fresh.close();
	ce_mcp_stop();

	/* chimera-mcp's own comparison: the tools each side lacks are named */
	const std::vector<std::string> windowTools = { "status", "a_new_tool" };
	const std::string said = chimera::mcpBuildMismatch(false, "0123456789ab", &windowTools, "C:\\Chimera\\bin\\chimera-mcp.exe");
	assert(has(said, "0123456789ab") && has(said, "Chimera has tools this chimera-mcp does not offer: a_new_tool")
		&& has(said, "This chimera-mcp offers tools Chimera does not have: controls") && has(said, "C:\\Chimera\\bin\\chimera-mcp.exe"));
	assert(chimera::mcpBuildMismatch(false, CE_BUILD_COMMIT, &windowTools, "").empty());
	ce_mcp_program(nullptr);
}

/* chimera-mcp lists the window's tools while one is reached, says a window of
 * another build at initialize, tells the agent's program the list changed,
 * and passes on a call to a tool only the window has (issue 571) */
void theListing()
{
	const char *error = nullptr;
	std::string client, said;
	{
		/* this build's window: no warning, its list is this program's, nothing changed */
		chimera::McpLink link;
		chimera::mcpSetWindowListing([&link] { return link.windowTools(); }, [&link] { return link.greet(); });
		const chimera::McpExecutor execute = [&](const std::string &tool, const std::string &arguments) { return link.call(tool, arguments); };
		assert(ce_mcp_start(&error) == 1);
		said = chimera::mcpHandleLine(
			"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\"}}", execute, &client);
		assert(has(said, "\"listChanged\":true") && !has(said, "WARNING"));
		assert(has(link.windowTools(), "\"trace_memory\"") && !link.takeToolsChanged());
		chimera::mcpSetWindowListing(nullptr, nullptr);
		ce_mcp_stop();
	}

	/* a window of another build, with a tool this program has not */
	chimera::McpLink other;
	chimera::mcpSetWindowListing([&other] { return other.windowTools(); }, [&other] { return other.greet(); });
	const chimera::McpExecutor viaOther = [&](const std::string &tool, const std::string &arguments) { return other.call(tool, arguments); };
	chimera::PipeServer window;
	std::string openError;
	assert(window.open(openError));
	std::atomic<bool> done{ false };
	std::thread answering([&] {
		std::string line;
		while (!done.load())
		{
			if (window.wait(20, line) != PipeEvent::Line) continue;
			if (has(line, "\"hello\""))
				window.send("{\"hello\":\"chimera\",\"build\":\"fakebuild0001\",\"tools\":[\"status\",\"a_new_tool\"],"
					"\"definitions\":[{\"name\":\"status\",\"description\":\"s\",\"inputSchema\":{\"type\":\"object\"}},"
					"{\"name\":\"a_new_tool\",\"description\":\"new\",\"inputSchema\":{\"type\":\"object\"}}]}");
			else if (has(line, "\"a_new_tool\""))
			{
				const size_t at = line.find("\"id\":");
				const std::string id = line.substr(at + 5, line.find_first_of(",}", at) - at - 5);
				window.send("{\"id\":" + id + ",\"content\":[{\"type\":\"text\",\"text\":\"ran the new tool\"}],\"isError\":false}");
			}
		}
	});
	said = chimera::mcpHandleLine(
		"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\"}}", viaOther, &client);
	std::fprintf(stderr, "a window of another build, at initialize: %s\n", said.c_str());
	assert(has(said, "fakebuild0001") && has(said, "a_new_tool"));
	assert(other.takeToolsChanged() && !other.takeToolsChanged());
	said = chimera::mcpHandleLine("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}", viaOther, &client);
	assert(has(said, "\"a_new_tool\"") && !has(said, "\"trace_memory\""));
	said = chimera::mcpHandleLine(
		"{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"a_new_tool\",\"arguments\":{}}}", viaOther, &client);
	assert(has(said, "ran the new tool"));
	done.store(true);
	answering.join();
	window.close();
	chimera::mcpSetWindowListing(nullptr, nullptr);
}

/* A person turns tools off (issue 732). The window lists only the others to
 * chimera-mcp, and the agent's program is shown only those; a call of one
 * that is off is refused, naming where it is turned on, and never reaches the
 * frontend; and turned on or off while an agent is connected, the window
 * sends its list again, which chimera-mcp passes on at once as
 * notifications/tools/list_changed. */
void theToolsOff()
{
	/* every tool of the window is in an area, and on until turned off */
	{
		cJSON *tools = cJSON_Parse(ce_mcp_tools());
		const cJSON *t = nullptr;
		int count = 0;
		cJSON_ArrayForEach(t, tools)
		{
			count++;
			const cJSON *group = cJSON_GetObjectItemCaseSensitive(t, "group");
			assert(cJSON_IsString(group) && std::strcmp(group->valuestring, "other") != 0);
			assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(t, "on")));
		}
		assert(count > 50);
		cJSON_Delete(tools);
	}
	ce_mcp_tools_off("run_lua, trace_cpu,no_such_tool");
	assert(has(ce_mcp_tools(), "{\"name\":\"run_lua\",\"group\":\"lua\",\"changes\":true,\"on\":false}"));
	assert(has(ce_mcp_tools(), "{\"name\":\"lua_console\",\"group\":\"lua\",\"changes\":false,\"on\":true}"));
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	chimera::McpLink link;
	chimera::mcpSetWindowListing([&link] { return link.windowTools(); }, [&link] { return link.greet(); });
	const chimera::McpExecutor execute = [&](const std::string &tool, const std::string &arguments) { return link.call(tool, arguments); };
	/* as chimera-mcp does: what it writes to the agent's program, and the
	 * list's change told at once */
	std::mutex writtenLock;
	std::vector<std::string> written;
	{
		chimera::McpServer server([&](const std::string &tool, const std::string &arguments, const std::atomic<bool> &cancelled) {
			return link.call(tool, arguments, &cancelled);
		}, [&](const std::string &line) {
			std::lock_guard<std::mutex> hold(writtenLock);
			written.push_back(line);
		}, nullptr);
		std::string client;
		std::string said = chimera::mcpHandleLine(
			"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\"}}", execute, &client);
		assert(has(said, "\"listChanged\":true") && !has(said, "WARNING"));
		/* the window's list is not this program's: the agent's program is to ask again */
		assert(link.takeToolsChanged());
		link.onToolsChanged([&] {
			if (link.takeToolsChanged()) server.send("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/tools/list_changed\"}");
		});
		said = chimera::mcpHandleLine("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}", execute, &client);
		assert(has(said, "\"status\"") && has(said, "\"lua_console\"") && !has(said, "\"run_lua\"") && !has(said, "\"trace_cpu\""));

		/* a call of a tool that is off: refused, with where to turn it on */
		std::string hostTool;
		chimera::McpResult result = callThroughServer(link, "run_lua", "{\"code\":\"return 1\"}", "{}", &hostTool);
		assert(result.isError && has(textOf(result), "'run_lua' is turned off") && has(textOf(result), "Tools > MCP Server... > Choose Tools..."));
		assert(hostTool.empty());
		/* the same through the protocol, as the agent's program sees it: a tool's error */
		std::atomic<bool> done{ false };
		std::thread agent([&] {
			said = chimera::mcpHandleLine(
				"{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"trace_cpu\",\"arguments\":{}}}", execute, &client);
			done = true;
		});
		for (auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10); !done.load() && std::chrono::steady_clock::now() < until;)
		{
			uint64_t id = 0;
			const char *name = nullptr, *args = nullptr;
			if (ce_mcp_pending() != 0) ce_mcp_service(nullptr, nullptr, "{}", &id, &name, &args);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		agent.join();
		assert(has(said, "\"isError\":true") && has(said, "'trace_cpu' is turned off"));
		/* the others still run */
		result = callThroughServer(link, "status", "{}");
		assert(!result.isError);

		/* turned on while the agent is connected: the list comes again and the agent's program is told */
		ce_mcp_tools_off("trace_cpu");
		bool told = false;
		for (auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5); !told && std::chrono::steady_clock::now() < until;)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
			std::lock_guard<std::mutex> hold(writtenLock);
			for (const std::string &line : written) told = told || has(line, "notifications/tools/list_changed");
		}
		assert(told);
		said = chimera::mcpHandleLine("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/list\"}", execute, &client);
		assert(has(said, "\"run_lua\"") && !has(said, "\"trace_cpu\""));
		/* the same list again changes nothing, and tells nothing */
		{
			std::lock_guard<std::mutex> hold(writtenLock);
			written.clear();
		}
		ce_mcp_tools_off("trace_cpu,");
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		{
			std::lock_guard<std::mutex> hold(writtenLock);
			assert(written.empty());
		}
		link.onToolsChanged(nullptr);
	}
	bool logged = false;
	for (uint64_t i = 0; i < ce_mcp_log_total(); i++)
		if (has(ce_mcp_log_line(i), "the agent may use")) logged = true;
	assert(logged);
	chimera::mcpSetWindowListing(nullptr, nullptr);
	ce_mcp_tools_off(nullptr);
	ce_mcp_stop();
	assert(has(ce_mcp_tools(), "{\"name\":\"trace_cpu\",\"group\":\"memory\",\"changes\":true,\"on\":true}"));
}

/* What one line written to the agent's program says: its id as JSON ("" for
 * none), whether it is an error result, its first text, and its method. */
struct Said
{
	std::string id, text, method, token;
	bool isError = false;
};
Said said(const std::string &line)
{
	Said out;
	cJSON *j = cJSON_Parse(line.c_str());
	const cJSON *id = cJSON_GetObjectItemCaseSensitive(j, "id");
	if (id != nullptr)
	{
		char *printed = cJSON_PrintUnformatted(id);
		out.id = printed;
		cJSON_free(printed);
	}
	const cJSON *method = cJSON_GetObjectItemCaseSensitive(j, "method");
	if (cJSON_IsString(method)) out.method = method->valuestring;
	const cJSON *token = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(j, "params"), "progressToken");
	if (cJSON_IsString(token)) out.token = token->valuestring;
	const cJSON *result = cJSON_GetObjectItemCaseSensitive(j, "result");
	out.isError = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result, "isError"));
	const cJSON *text = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(result, "content"), 0), "text");
	if (cJSON_IsString(text)) out.text = text->valuestring;
	cJSON_Delete(j);
	return out;
}

/* The lines chimera-mcp writes to the agent's program, from any thread. */
struct Written
{
	std::mutex lock;
	std::condition_variable more;
	std::vector<std::string> lines;
	void add(const std::string &line)
	{
		std::lock_guard<std::mutex> hold(lock);
		lines.push_back(line);
		more.notify_all();
	}
	/* the answer to request `id` (as JSON), waited for up to `ms`; false when none came */
	bool answer(const std::string &id, int ms, Said &out)
	{
		std::unique_lock<std::mutex> hold(lock);
		return more.wait_for(hold, std::chrono::milliseconds(ms), [&] {
			for (const std::string &l : lines)
			{
				const Said s = said(l);
				if (s.id == id && s.method.empty())
				{
					out = s;
					return true;
				}
			}
			return false;
		});
	}
	bool progressFor(const std::string &token, int ms)
	{
		std::unique_lock<std::mutex> hold(lock);
		return more.wait_for(hold, std::chrono::milliseconds(ms), [&] {
			for (const std::string &l : lines)
				if (said(l).method == "notifications/progress" && said(l).token == token) return true;
			return false;
		});
	}
};

std::string toolCall(int id, const char *tool, const char *more = "")
{
	return "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) + ",\"method\":\"tools/call\",\"params\":{\"name\":\"" + tool +
		"\",\"arguments\":{}" + more + "}}";
}

std::string cancelOf(int id)
{
	return "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/cancelled\",\"params\":{\"requestId\":" + std::to_string(id) +
		",\"reason\":\"timed out\"}}";
}

/* A slow call and a failed one (issue 693): a tool call ran longer than the
 * agent's program waits (138 s against 60), and then failed. Its error went to
 * the log and never reached the agent, and every call after it timed out too
 * until the server was started again: chimera-mcp answered one line at a time,
 * so everything the agent sent waited behind the slow call, and a call the
 * agent gave up on still ran to its end. Now each call has a thread of its
 * own, the agent's cancel stops a call, and a call that would wait behind a
 * long one is answered at once with why. */
void slowCalls()
{
	/* chimera-mcp's loop, with a runner that stands for the window */
	{
		Written out;
		std::atomic<bool> release{ false }, sawCancel{ false };
		const chimera::McpRunner run = [&](const std::string &tool, const std::string &, const std::atomic<bool> &cancelled) {
			if (tool == "capture_series")
			{
				while (!cancelled.load() && !release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
				if (cancelled.load()) sawCancel = true;
				return chimera::mcpError("The playback position stopped on frame 870, not on frame 871: the pictures were interrupted.");
			}
			chimera::McpResult r;
			r.content = chimera::mcpTextContent("ran " + tool);
			return r;
		};
		chimera::McpServer server(run, [&](const std::string &line) { out.add(line); }, nullptr);
		server.setProgressEvery(50);
		Said s;
		server.line(toolCall(1, "capture_series", ",\"_meta\":{\"progressToken\":\"p1\"}"));
		/* while it runs, a ping and another call are answered */
		server.line("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"ping\"}");
		server.line(toolCall(3, "status"));
		assert(out.answer("2", 2000, s));
		assert(out.answer("3", 2000, s) && !s.isError && s.text == "ran status");
		assert(!out.answer("1", 0, s));
		/* the slow call is said to be running, to a program that gave a token */
		assert(out.progressFor("p1", 2000));
		/* it fails: the failure is its answer, an error result */
		release = true;
		assert(out.answer("1", 2000, s) && s.isError && has(s.text, "the pictures were interrupted"));
		/* a call the agent's program gives up on is told so, and not answered */
		release = false;
		server.line(toolCall(4, "capture_series"));
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		server.line(cancelOf(4));
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
		while (!sawCancel.load() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(2));
		assert(sawCancel.load());
		server.line(toolCall(5, "status"));
		assert(out.answer("5", 2000, s) && !s.isError);
		assert(!out.answer("4", 200, s));
	}

	/* The whole way: chimera-mcp's loop, the link, and the server in the
	 * window, with this test's thread as the window that holds a call it runs
	 * (as it holds a capture_series while it plays to each picture) and
	 * answers it late, with an error. */
	chimera::mcpBusyLimitsForTests(300, 100);
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	chimera::McpLink link;
	link.setClient("Slow Agent 1.0");
	Written out;
	std::atomic<bool> stop{ false }, sawCancelled{ false };
	std::atomic<int> answerAfterMs{ 1500 };
	std::thread window([&] {
		uint64_t held = 0;
		std::chrono::steady_clock::time_point since;
		while (!stop.load())
		{
			uint64_t id = 0;
			const char *name = nullptr, *args = nullptr;
			/* as the window does: nothing else is taken up while a call it runs is held */
			if (held == 0 && ce_mcp_pending() != 0 && ce_mcp_service(nullptr, nullptr, "{}", &id, &name, &args) == 1)
			{
				held = id;
				since = std::chrono::steady_clock::now();
			}
			if (held != 0 && ce_mcp_cancelled(held) == 1)
			{
				ce_mcp_answer(nullptr, held, "", 1);
				sawCancelled = true;
				held = 0;
			}
			if (held != 0 && std::chrono::steady_clock::now() - since >= std::chrono::milliseconds(answerAfterMs.load()))
			{
				ce_mcp_answer(nullptr, held, "The playback position stopped on frame 870, not on frame 871: the pictures were interrupted.", 1);
				held = 0;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	});
	{
		chimera::McpServer server([&](const std::string &tool, const std::string &arguments, const std::atomic<bool> &cancelled) {
			return link.call(tool, arguments, &cancelled);
		}, [&](const std::string &line) { out.add(line); }, nullptr);
		Said s;
		server.line(toolCall(1, "list_markers"));
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		/* behind a call that has run long, a call is told so at once, not left to time out */
		server.line(toolCall(2, "status"));
		assert(out.answer("2", 1200, s));
		std::fprintf(stderr, "a call behind a long one: %s\n", s.text.c_str());
		assert(s.isError && has(s.text, "still running list_markers"));
		/* the long call fails late: its error reaches the agent */
		assert(out.answer("1", 4000, s) && s.isError && has(s.text, "the pictures were interrupted"));
		/* and the next call is run as usual */
		server.line(toolCall(3, "status"));
		assert(out.answer("3", 2000, s) && !s.isError && has(s.text, "\"machine_open\":false"));
		/* a long call the agent's program cancels: the window is told and stops it; no answer reaches the agent */
		answerAfterMs = 60000;
		server.line(toolCall(4, "list_markers"));
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		server.line(cancelOf(4));
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
		while (!sawCancelled.load() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(2));
		assert(sawCancelled.load());
		server.line(toolCall(5, "status"));
		assert(out.answer("5", 2000, s) && !s.isError);
		assert(!out.answer("4", 200, s));
		bool logged = false;
		for (uint64_t i = 0; i < ce_mcp_log_total(); i++)
			logged = logged || (has(ce_mcp_log_line(i), "list_markers") && has(ce_mcp_log_line(i), "Cancelled by the agent's program"));
		assert(logged);
	}
	stop = true;
	window.join();
	ce_mcp_stop();
	chimera::mcpBusyLimitsForTests(10000, 1000);
}
/* how many lines of the server's log since line `from` hold `part` */
int logged(uint64_t from, const char *part)
{
	int n = 0;
	for (uint64_t i = from; i < ce_mcp_log_total(); i++) n += has(ce_mcp_log_line(i), part) ? 1 : 0;
	return n;
}

/* The window in this test: it takes the calls as they come, and holds a
 * list_markers (as it holds a call that moves the machine) until it is let
 * go, or cancelled. */
struct HoldingWindow
{
	/* deaf: a cancel does not let the call go, as a call that changes something
	 * runs to its end (issue 808) */
	std::atomic<bool> stop{ false }, letGo{ false }, deaf{ false };
	std::atomic<int> held{ 0 }, cancelled{ 0 };
	std::thread thread;
	HoldingWindow() : thread([this] { run(); }) {}
	~HoldingWindow()
	{
		stop = true;
		thread.join();
	}
	void run()
	{
		uint64_t holding = 0;
		while (!stop.load())
		{
			uint64_t id = 0;
			const char *name = nullptr, *args = nullptr;
			if (holding == 0 && ce_mcp_pending() != 0 && ce_mcp_service(nullptr, nullptr, "{}", &id, &name, &args) == 1)
			{
				holding = id;
				held++;
			}
			const bool given = holding != 0 && !deaf.load() && ce_mcp_cancelled(holding) == 1;
			if (holding != 0 && (given || letGo.load()))
			{
				if (given) cancelled++;
				ce_mcp_answer(nullptr, holding, "{\"markers\":[]}", 0);
				holding = 0;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
};

template <typename Ready>
bool soon(const Ready &ready)
{
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (!ready() && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(2));
	return ready();
}

/* A call that ends leaves nothing of the connection behind with its thread
 * (issue 693). Windows cancels what a thread has waiting when the thread
 * ends; the first version of this had the calls' own threads read the pipe, so a
 * call cancelled while its read waited (or one that timed out) took the
 * connection with it, and the next was told the server had stopped. Linux
 * has no such reads: the old code passes this there. */
void aCallThatEnds()
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	const uint64_t from = ce_mcp_log_total();
	{
		chimera::McpLink link;
		HoldingWindow window;
		/* one call, cancelled after a wait of its own has timed out many times */
		std::atomic<bool> giveUp{ false };
		chimera::McpResult first;
		std::thread call([&] { first = link.call("list_markers", "{}", &giveUp); });
		assert(soon([&] { return window.held.load() == 1; }));
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		giveUp = true;
		call.join();   /* its thread has ended */
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		assert(first.isError && has(textOf(first), "cancelled"));
		assert(soon([&] { return window.cancelled.load() == 1; }));
		chimera::McpResult next;
		std::thread([&] { next = link.call("status", "{}"); }).join();
		std::fprintf(stderr, "after a call that ended: %s\n", textOf(next).c_str());
		assert(!next.isError && has(textOf(next), "\"machine_open\":false"));

		assert(logged(from, "an agent's program connected") == 1 && logged(from, " disconnected") == 0);
	}
	ce_mcp_stop();
}

/* and beside another: the first's thread ends while the second waits */
void aCallBesideOneThatEnds()
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	const uint64_t from = ce_mcp_log_total();
	{
		chimera::McpLink link;
		HoldingWindow window;
		std::atomic<bool> giveUp{ false };
		chimera::McpResult first, second;
		std::atomic<bool> answered{ false };
		std::thread one([&] { first = link.call("list_markers", "{}", &giveUp); });
		assert(soon([&] { return window.held.load() == 1; }));
		std::thread two([&] { second = link.call("status", "{}"); answered = true; });
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		assert(!answered.load());   /* behind the first, which the window holds */
		giveUp = true;
		one.join();
		two.join();
		std::fprintf(stderr, "beside a call that ended: %s\n", textOf(second).c_str());
		assert(!second.isError && has(textOf(second), "\"machine_open\":false"));
		/* all on one connection */
		assert(logged(from, "an agent's program connected") == 1 && logged(from, " disconnected") == 0);
	}
	ce_mcp_stop();
}

/* A pipe closed by another thread than the one whose read on it waits, which
 * is still there (issue 693): on Windows the close cancelled only its own
 * thread's reads, and then waited for that one for ever. */
void closedByAnotherThread()
{
	std::string error, line;
	chimera::PipeServer server;
	chimera::PipeClient client;
	assert(server.open(error) && client.connect(error) && client.send("hello"));
	assert(next(server, line) == PipeEvent::Connected && next(server, line) == PipeEvent::Line);
	std::atomic<bool> waited{ false }, done{ false };
	std::thread reader([&] {
		std::string none;
		assert(client.wait(20, none) == PipeEvent::Nothing && server.wait(20, none) == PipeEvent::Nothing);
		waited = true;
		while (!done.load()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
	});
	assert(soon([&] { return waited.load(); }));
	std::fprintf(stderr, "closing from another thread\n");
	client.close();
	server.close();
	std::fprintf(stderr, "closed from another thread\n");
	done = true;
	reader.join();
}

/* BEGIN faults */
/* Two calls whose sends fail on one dead connection (issue 693): the first
 * reaches the window again and its call is begun, and only then does the
 * second go on from its failed send. The connection it leaves is the dead
 * one, not the first's new one. */
void twoFailedSends()
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	const uint64_t from = ce_mcp_log_total();
	{
		chimera::McpLink link;
		HoldingWindow window;
		chimera::McpResult result = link.call("status", "{}");
		assert(!result.isError);

		std::atomic<int> failures{ 0 };
		std::atomic<bool> goOn{ false };
		chimera::mcpSendFaultForTests(
			[&](const std::string &) { return failures.load() < 2; },
			[&] {
				/* the first to fail waits here; the second goes straight on */
				if (failures++ == 0) while (!goOn.load()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
			});
		chimera::McpResult late, early;
		std::thread b([&] { late = link.call("status", "{}"); });
		assert(soon([&] { return failures.load() == 1; }));
		std::thread a([&] { early = link.call("list_markers", "{}"); });
		assert(soon([&] { return window.held.load() == 1; }));   /* a's call, on its new connection */
		goOn = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		window.letGo = true;
		a.join();
		b.join();
		chimera::mcpSendFaultForTests(nullptr, nullptr);
		std::fprintf(stderr, "the call that reached the window again: %s\nthe one that failed beside it: %s\n",
			textOf(early).c_str(), textOf(late).c_str());
		assert(!early.isError && textOf(early) == "{\"markers\":[]}");
		assert(!late.isError && has(textOf(late), "\"machine_open\":false"));
		assert(logged(from, "the agent's program is") == 2);   /* the first connection and a's */
	}

	/* two calls with no connection yet reach the window once, together */
	{
		const uint64_t again = ce_mcp_log_total();
		chimera::McpLink link;
		HoldingWindow window;
		chimera::McpResult r1, r2;
		std::thread a([&] { r1 = link.call("status", "{}"); });
		std::thread b([&] { r2 = link.call("status", "{}"); });
		a.join();
		b.join();
		assert(!r1.isError && !r2.isError && logged(again, "the agent's program is") == 1);

		/* a cancel that could not be sent: that connection is left, and the
		 * next call is run on another */
		std::atomic<bool> giveUp{ false };
		chimera::mcpSendFaultForTests([](const std::string &line) { return has(line, "\"cancel\""); }, nullptr);
		std::thread c([&] { r1 = link.call("list_markers", "{}", &giveUp); });
		assert(soon([&] { return window.held.load() == 1; }));
		giveUp = true;
		c.join();
		window.letGo = true;
		chimera::mcpSendFaultForTests(nullptr, nullptr);
		r2 = link.call("status", "{}");
		const int greetings = logged(again, "the agent's program is");
		if (r2.isError || greetings != 2)
		{
			std::fprintf(stderr, "after a cancel that could not be sent: %s%s (greetings %d, 2 expected)\n",
				r2.isError ? "REFUSED: " : "", textOf(r2).c_str(), greetings);
			for (uint64_t i = again; i < ce_mcp_log_total(); i++) std::fprintf(stderr, "  %s\n", ce_mcp_log_line(i));
		}
		assert(!r2.isError && greetings == 2);
	}
	ce_mcp_stop();
}
/* END faults */

/* a greeting's id as a window reads it, "" for none */
std::string greetingOf(const std::string &hello)
{
	cJSON *said = cJSON_Parse(hello.c_str());
	const cJSON *id = cJSON_GetObjectItemCaseSensitive(said, "greeting");
	const std::string out = cJSON_IsString(id) ? id->valuestring : "";
	cJSON_Delete(said);
	return out;
}

std::string greetingAnswer(const std::string &id)
{
	return "{\"hello\":\"chimera\",\"greeting\":\"" + id + "\",\"build\":\"" CE_BUILD_COMMIT "\"}";
}

/* BEGIN ids */
/* Greetings' ids (2026-12-01): no two alike, whichever program makes them */
void greetingIds(const char *program)
{
	std::vector<std::string> made;
	for (int i = 0; i < 1000; i++) made.push_back(chimera::mcpGreetingId());
#ifndef _WIN32
	/* and other runs of the program do not make the same ones again */
	for (int run = 0; run < 2; run++)
	{
		FILE *other = popen(("'" + std::string(program) + "' --greeting-ids").c_str(), "r");
		assert(other != nullptr);
		char text[128];
		int lines = 0;
		while (std::fgets(text, sizeof text, other) != nullptr)
		{
			made.emplace_back(text, std::strcspn(text, "\n"));
			lines++;
		}
		assert(pclose(other) == 0 && lines == 3);
	}
#else
	(void)program;
#endif
	for (const std::string &id : made) assert(id.size() == 32 && chimera::mcpGreetingIdGood(id));
	std::sort(made.begin(), made.end());
	assert(std::adjacent_find(made.begin(), made.end()) == made.end());

	/* the window gives an id back as it came, and "" for what is none; it
	 * answers every greeting, says the field each time, and logs none */
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	const uint64_t from = ce_mcp_log_total();
	{
		chimera::PipeClient raw;
		std::string connectError, line;
		assert(raw.connect(connectError));
		const std::string longest(64, 'Z');
		const std::vector<std::pair<std::string, std::string>> given = {
			{ "\"Mark-09azAZ\"", "Mark-09azAZ" }, { "\"" + longest + "\"", longest }, { "\"" + longest + "Z\"", "" },
			{ "\"" + std::string(100000, 'a') + "\"", "" }, { "\"\"", "" }, { "7", "" }, { "null", "" }, { "true", "" },
			{ "{\"a\":1}", "" }, { "[\"Mark-09azAZ\"]", "" }, { "\"../Mark/x\"", "" }, { "\"Mark\\nx\"", "" },
			{ "\"Mark\\\"x\"", "" }, { "\"Mark x\"", "" }, { "\"Mark\\u00e9\"", "" }, { "", "" },
		};
		for (const auto &g : given)
		{
			assert(raw.send("{\"hello\":\"Raw\"" + (g.first.empty() ? std::string() : ",\"greeting\":" + g.first) + "}"));
			do assert(next(raw, line) == PipeEvent::Line); while (!has(line, "\"hello\""));
			cJSON *said = cJSON_Parse(line.c_str());
			const cJSON *back = cJSON_GetObjectItemCaseSensitive(said, "greeting");
			if (!cJSON_IsString(back) || g.second != back->valuestring)
				std::fprintf(stderr, "the greeting id %s came back as %s\n", g.first.substr(0, 80).c_str(), cJSON_IsString(back) ? back->valuestring : "(none)");
			assert(cJSON_IsString(back) && g.second == back->valuestring);
			/* what the window always said is there still (issue 571) */
			assert(cJSON_IsString(cJSON_GetObjectItemCaseSensitive(said, "build")) && cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(said, "definitions")));
			cJSON_Delete(said);
		}
		assert(logged(from, "Mark") == 0 && logged(from, "ZZZZ") == 0 && logged(from, "aaaa") == 0);
	}
	ce_mcp_stop();
}

/* Which greeting answer a link takes. The window here sends what a case says
 * before its own answer, holds that back, and is given no call meanwhile;
 * then the call comes, once. */
void greetingAnswers()
{
	struct Case
	{
		const char *name;
		std::vector<std::string> before;   /* each a line of its own, before the answer */
		std::string joined;                /* on the answer's own line, before it */
		std::string late;                  /* after it, before the call's answer */
	};
	const std::string other = "{\"hello\":\"chimera\",\"build\":\"leftover0001\",\"greeting\":";
	const std::string none = "{\"hello\":\"chimera\",\"build\":\"leftover0001\"}";
	const std::vector<Case> cases = {
		{ "another id", { other + "\"0123456789abcdef0123456789abcdef\"}" }, "", "" },
		{ "no id, to an older client", { other + "\"\"}" }, "", "" },
		{ "two, with and without", { other + "\"0123456789abcdef0123456789abcdef\"}", other + "\"\"}" }, "", "" },
		{ "two with ids", { other + "\"aaaa\"}", other + "\"bbbb\"}" }, "", "" },
		{ "a number", { other + "7}" }, "", "" },
		{ "null", { other + "null}" }, "", "" },
		{ "an object", { other + "{\"a\":1}}" }, "", "" },
		{ "a list of the id", { other + "[\"$ID\"]}" }, "", "" },
		{ "true", { other + "true}" }, "", "" },
		{ "huge", { other + "\"" + std::string(20000, 'a') + "\"}" }, "", "" },
		{ "the id and more", { other + "\"$IDa\"}" }, "", "" },
		{ "part of the id", { other + "\"$HALF\"}" }, "", "" },
		{ "no field, from a window that knows ids", { other + "\"\"}", none }, "", "" },
		{ "another call's answer, with a greeting answer in its text",
			{ "{\"id\":1,\"content\":[{\"type\":\"text\",\"text\":\"{\\\"hello\\\":\\\"chimera\\\"}\"}],\"isError\":false}" }, "", "" },
		{ "not JSON", { "{\"hello\":\"chimera\",\"build\":" }, "", "" },
		{ "a part of an answer before it", {}, "{\"id\":7,\"content\":[{\"type\":\"text\",\"text\":\"{\\\"hello\\\":\\\"chimera\\\"", "" },
		{ "another's, late", {}, "", other + "\"0123456789abcdef0123456789abcdef\"}" },
		{ "one with no field, late", {}, "", none },
	};
	for (const Case &c : cases)
	{
		chimera::PipeServer window;
		std::string openError;
		assert(window.open(openError));
		std::atomic<bool> done{ false }, early{ false };
		std::atomic<int> greetings{ 0 }, calls{ 0 };
		std::thread answering([&] {
			std::string line;
			while (!done.load())
			{
				if (window.wait(20, line) != PipeEvent::Line) continue;
				if (has(line, "\"hello\""))
				{
					greetings++;
					const std::string id = greetingOf(line);
					for (std::string text : c.before)
					{
						const size_t whole = text.find("$ID"), half = text.find("$HALF");
						if (whole != std::string::npos) text.replace(whole, 3, id);
						if (half != std::string::npos) text.replace(half, 5, id.substr(0, id.size() / 2));
						window.send(text);
						const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
						while (std::chrono::steady_clock::now() < until)
							if (window.wait(10, line) == PipeEvent::Line) early = true;
					}
					window.send(c.joined + greetingAnswer(id));
				}
				else if (has(line, "\"tool\""))
				{
					calls++;
					if (!c.late.empty()) window.send(c.late);
					const size_t at = line.find("\"id\":");
					window.send("{\"id\":" + line.substr(at + 5, line.find_first_of(",}", at) - at - 5)
						+ ",\"content\":[{\"type\":\"text\",\"text\":\"ran\"}],\"isError\":false}");
				}
			}
		});
		{
			chimera::McpLink link;
			const chimera::McpResult one = link.call("status", "{}"), two = link.call("status", "{}");
			const bool right = !early.load() && !one.isError && !two.isError && textOf(one) == "ran" && textOf(two) == "ran"
				&& !has(one.content, "leftover0001") && !has(two.content, "leftover0001") && greetings.load() == 1 && calls.load() == 2;
			if (!right)
				std::fprintf(stderr, "greeting answers, %s: %s / %s (early %d, greetings %d, calls %d)\n", c.name,
					one.content.substr(0, 200).c_str(), two.content.substr(0, 200).c_str(), early.load(), greetings.load(), calls.load());
			assert(right);
		}
		done = true;
		answering.join();
	}

	/* Windows that know no ids: taken at once, with what they say of their
	 * build (issue 571). And one that never gives the id back: greeted
	 * once, given no call, and not waited for longer than before. */
	for (const std::string &says : { std::string("{\"hello\":\"chimera\",\"build\":\"olderwindow01\",\"tools\":[\"status\",\"an_old_tool\"]}"),
			 std::string("{\"hello\":\"chimera\"}"), other + "\"0123456789abcdef0123456789abcdef\"}" })
	{
		const bool never = has(says, "\"greeting\"");
		chimera::PipeServer window;
		std::string openError;
		assert(window.open(openError));
		std::atomic<bool> done{ false };
		std::atomic<int> greetings{ 0 }, calls{ 0 };
		std::thread answering([&] {
			std::string line;
			while (!done.load())
			{
				if (window.wait(20, line) != PipeEvent::Line) continue;
				if (has(line, "\"hello\""))
				{
					greetings++;
					window.send(says);
				}
				else if (has(line, "\"tool\""))
				{
					calls++;
					window.send("{\"id\":1,\"content\":[{\"type\":\"text\",\"text\":\"ran\"}],\"isError\":false}");
				}
			}
		});
		{
			chimera::McpLink link;
			const auto began = std::chrono::steady_clock::now();
			const chimera::McpResult r = link.call("status", "{}");
			const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
			std::fprintf(stderr, "a window that says %s: %s after %lld ms (greetings %d, calls %d)\n", says.substr(0, 60).c_str(),
				r.isError ? textOf(r).substr(0, 60).c_str() : "ran", ms, greetings.load(), calls.load());
			if (never) assert(r.isError && has(textOf(r), "did not answer") && calls.load() == 0 && ms >= 2900 && ms < 4500);
			else assert(!r.isError && calls.load() == 1 && ms < 1500 && has(r.content, has(says, "olderwindow01") ? "olderwindow01" : "older than 2026-11-12"));
			if (has(says, "an_old_tool")) assert(has(r.content, "an_old_tool"));
			assert(greetings.load() == 1);
		}
		done = true;
		answering.join();
	}
}

#ifndef _WIN32
/* A window started while a link opens the pipe (2026-12-01): the end it has
 * open already is the last window's, whose answers would look as a window's
 * that knows no ids. It opens both ends again, and only the new window is
 * greeted. */
void windowStartedMeanwhile()
{
	std::atomic<bool> armed{ false }, started{ false };
	std::atomic<int> mixed{ 0 };
	chimera::PipeServer before, after;
	chimera::pipePointForTests([&](const char *point) {
		if (armed.load() && std::strcmp(point, "client-half-open") == 0)
		{
			armed = false;
			std::string openError;
			assert(before.send("{\"hello\":\"chimera\",\"build\":\"leftover0001\"}"));
			before.close();
			assert(after.open(openError));
			started = true;
		}
		if (std::strcmp(point, "client-mixed") == 0) mixed++;
	});
	{
		/* (it can send once it has seen a client come, and not yet go) */
		std::string error, line;
		chimera::PipeClient gone;
		assert(before.open(error) && gone.connect(error) && gone.send("{\"hello\":\"gone\"}"));
		assert(next(before, line) == PipeEvent::Connected && next(before, line) == PipeEvent::Line);
	}
	armed = true;
	std::atomic<bool> done{ false };
	std::atomic<int> greetings{ 0 }, calls{ 0 };
	std::thread answering([&] {
		std::string line;
		while (!started.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		while (!done.load())
		{
			if (after.wait(20, line) != PipeEvent::Line) continue;
			if (has(line, "\"hello\""))
			{
				greetings++;
				after.send(greetingAnswer(greetingOf(line)));
			}
			else if (has(line, "\"tool\""))
			{
				calls++;
				after.send("{\"id\":1,\"content\":[{\"type\":\"text\",\"text\":\"ran\"}],\"isError\":false}");
			}
		}
	});
	{
		chimera::McpLink link;
		const chimera::McpResult r = link.call("status", "{}");
		std::fprintf(stderr, "a window started meanwhile: %s (mixed %d, greetings %d, calls %d)\n", r.content.substr(0, 160).c_str(),
			mixed.load(), greetings.load(), calls.load());
		assert(!r.isError && textOf(r) == "ran" && !has(r.content, "leftover0001"));
		assert(mixed.load() == 1 && greetings.load() == 1 && calls.load() == 1);
	}
	done = true;
	answering.join();
	after.close();
	chimera::pipePointForTests(nullptr);
}
#endif
/* END ids */

#ifndef _WIN32
/* A link that leaves the window and reaches it again at once, while the
 * window's end is still finding that it left (CI, 2026-12-01: one failure on
 * a Mac). The window here is the test's own, and each order of events is
 * made to happen: an end waits at a point until the other has passed its own.
 * In each, the call must be answered, and the window must see it once. */
struct Order
{
	std::mutex lock;
	std::condition_variable changed;
	std::vector<std::string> passed;
	void pass(const std::string &point)
	{
		std::lock_guard<std::mutex> hold(lock);
		passed.push_back(point);
		changed.notify_all();
	}
	/* waits until the point has been passed this many times; false when it
	 * was not within `ms` */
	bool waitFor(const std::string &point, int times = 1, int ms = 2000)
	{
		std::unique_lock<std::mutex> hold(lock);
		return changed.wait_for(hold, std::chrono::milliseconds(ms), [&] { return std::count(passed.begin(), passed.end(), point) >= times; });
	}
	int count(const std::string &point)
	{
		std::lock_guard<std::mutex> hold(lock);
		return static_cast<int>(std::count(passed.begin(), passed.end(), point));
	}
};

/* `leftOver`: what the window sends the link, once it has opened its
 * reading end; by default an old answer in the "old answer" order and nothing
 * in the others. "$FIRST" in it is the first greeting's id. "old answer,
 * held": the link is also held where it has found nothing to read, until the
 * window has been given its call, if it has sent one by then. */
void reachedWhileItLeaves(const char *which, const char *leftOverGiven = nullptr)
{
	const bool held = has(which, ", held");
	const std::string order = held ? "old answer" : which;
	const char *leftOver = leftOverGiven != nullptr ? leftOverGiven : order == "old answer" ? "{\"id\":777,\"content\":[],\"isError\":false}" : "";
	Order o;
	std::atomic<bool> again{ false };   /* the second time the link reaches the window */
	/* the order has been made: set by the link's own thread at the point that
	 * makes it, so it is set before the call can end, and only there */
	std::atomic<bool> forced{ false };
	std::atomic<bool> closed{ false };   /* the window's writing end is closed, and it does not look at the pipe */
	chimera::pipePointForTests([&](const char *passed) {
		const std::string point = passed;
		if (!again.load() || forced.load()) return;
		if (order == "refused")
		{
			/* the link opens its end while the window's is closed */
			if (point == "client-refused") forced = o.count("server-not-reading") == 1;
			o.pass(point);
			if (point == "client-half-open") assert(o.waitFor("server-not-reading"));
			if (point == "server-not-reading") o.waitFor("client-refused");
		}
		else if (order == "not sent")
		{
			/* the link opens its end after the window saw the last one go, and
			 * before it closes its own, and sends its greeting after that */
			if (point == "client-not-sent") forced = o.count("server-not-reading") == 1;
			o.pass(point);
			if (point == "client-half-open") assert(o.waitFor("server-sees-end"));
			if (point == "server-sees-end") assert(o.waitFor("client-open"));
			if (point == "client-open") assert(o.waitFor("server-not-reading"));
			if (point == "server-not-reading") o.waitFor("client-not-sent");
		}
		else if (order == "old answer")
		{
			/* the window sends the last connection's answer when the link has
			 * opened its reading end, and sees the last one go before the
			 * link has opened the other */
			if (point == "client-half-open")
			{
				o.pass(point);
				assert(o.waitFor("window saw it go"));
			}
			/* and the link reads that answer, and then looks again and finds
			 * nothing, with the window's end still closed and its greeting not
			 * read. That the end is closed is the window's to say: a link
			 * that has just been given what was not its own is told of it by
			 * Linux, and by a Mac is not. (What it read and looked for before
			 * the window went was the last connection's.) */
			if (point == "client-read" && o.count("window saw it go") == 1) o.pass(point);
			if (point == "client-finds-nothing" && o.count("client-read") == 1)
			{
				/* held: the link is kept there until the window has run its
				 * call, if it sends one within half a second */
				const bool first = o.count("client-finds-nothing") == 0;
				const bool order = closed.load();   /* read now: the window opens its end again after the hold */
				o.pass(point);
				if (held && first && o.waitFor("call-sent", 1, 500)) o.waitFor("call-run");
				forced = order;
			}
		}
	});
	{
		chimera::PipeServer window;
		std::string openError;
		assert(window.open(openError));
		std::atomic<bool> done{ false };
		std::atomic<int> greetings{ 0 }, calls{ 0 };
		std::thread answering([&] {
			std::string line, firstId;
			while (!done.load())
			{
				/* (what is left over goes before the window looks at the pipe again) */
				if (*leftOver != '\0' && again.load() && o.count("left over") == 0)
				{
					assert(o.waitFor("client-half-open"));
					std::string text = leftOver;
					for (size_t at = text.find("$FIRST"); at != std::string::npos; at = text.find("$FIRST")) text.replace(at, 6, firstId);
					if (text.rfind("part:", 0) == 0)
					{
						/* the window's send adds the line's end: the part is
						 * written as a send that gave up part of the way leaves
						 * it, with none */
						const int fd = ::open((window.name() + "/from-chimera").c_str(), O_WRONLY | O_NONBLOCK);
						assert(fd >= 0 && ::write(fd, text.data() + 5, text.size() - 5) == static_cast<ssize_t>(text.size() - 5));
						::close(fd);
					}
					else assert(window.send(text));
					o.pass("left over");
				}
				if (order == "old answer" && again.load() && o.count("window saw it go") == 0)
				{
					while (window.wait(20, line) != PipeEvent::Disconnected) {}
					closed = true;
					o.pass("window saw it go");
					o.waitFor("client-finds-nothing");
					/* held: the window reads the greeting and the call together */
					if (held) o.waitFor("call-sent", 1, 500);
					closed = false;
				}
				if (window.wait(20, line) != PipeEvent::Line) continue;
				if (has(line, "\"hello\""))
				{
					if (greetings++ == 0) firstId = greetingOf(line);
					window.send(greetingAnswer(greetingOf(line)));
				}
				else if (has(line, "\"tool\""))
				{
					const size_t at = line.find("\"id\":");
					if (calls++ == 0) again = true;   /* before the answer: the link reaches it again only after */
					else o.pass("call-run");
					window.send("{\"id\":" + line.substr(at + 5, line.find_first_of(",}", at) - at - 5)
						+ ",\"content\":[{\"type\":\"text\",\"text\":\"ran\"}],\"isError\":false}");
				}
			}
		});
		{
			chimera::McpLink link;
			const chimera::McpResult first = link.call("status", "{}");
			assert(!first.isError);
			/* the next send fails, so the link leaves that connection and
			 * reaches the window again at once */
			std::atomic<int> failures{ 0 };
			chimera::mcpSendFaultForTests([&](const std::string &) {
				if (failures++ == 0) return true;
				o.pass("call-sent");
				return false;
			}, nullptr);
			const chimera::McpResult next = link.call("status", "{}");
			std::string shown = leftOver;   /* on one line */
			for (size_t at = shown.find('\n'); at != std::string::npos; at = shown.find('\n')) shown.replace(at, 1, "\\n");
			std::fprintf(stderr, "reached while it leaves, %s, left over %s: %s (order %s, greetings %d, calls %d)\n", which, shown.c_str(), textOf(next).c_str(),
				forced.load() ? "forced" : "NOT forced", greetings.load(), calls.load());
			assert(forced.load());
			assert(!next.isError && textOf(next) == "ran");
			assert(greetings.load() == 2 && calls.load() == 2);
			chimera::mcpSendFaultForTests(nullptr, nullptr);
		}
		done = true;
		answering.join();
	}
	chimera::pipePointForTests(nullptr);
}
#endif


/* The greeting's answer read with an old line before it (2026-12-02): the old
 * line is skipped, the answer is taken, and then the window goes before it
 * says the call has begun. The link must see it gone at once. It used to take
 * the old line, skipped, to mean that the window had not written yet, and
 * waited 30 seconds to say that Chimera was busy. Given 2 seconds here, and
 * then the call is given up. And the same without the old line, as before. */
void answerReadWithAnOldLine(bool oldLine)
{
	chimera::PipeServer window;
	std::string openError;
	assert(window.open(openError));
	std::atomic<bool> gone{ false };
	std::thread answering([&] {
		std::string line;
		for (;;)
		{
			if (window.wait(20, line) != PipeEvent::Line) continue;
			if (has(line, "\"hello\""))
				/* one write, so the link reads both at once */
				assert(window.send((oldLine ? std::string("{\"id\":777,\"content\":[],\"isError\":false}\n") : std::string())
					+ "{\"hello\":\"chimera\",\"build\":\"" CE_BUILD_COMMIT "\"}"));
			else if (has(line, "\"tool\"")) break;   /* the call has come, and the window goes */
		}
		window.close();
		gone = true;
	});
	{
		chimera::McpLink link;
		std::atomic<bool> giveUp{ false }, done{ false };
		chimera::McpResult r;
		std::thread call([&] { r = link.call("status", "{}", &giveUp); done = true; });
		const auto began = std::chrono::steady_clock::now();
		while (!done.load() && std::chrono::steady_clock::now() - began < std::chrono::seconds(2)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
		const bool seen = done.load();
		giveUp = true;
		call.join();
		std::fprintf(stderr, "the greeting's answer read %s, then the window goes: %s\n", oldLine ? "with an old line" : "alone",
			seen ? textOf(r).substr(0, 90).c_str() : "NOT SEEN within 2 s");
		assert(seen && r.isError && has(textOf(r), "while the call was running") == false && has(textOf(r), "was stopped"));
	}
	answering.join();
	assert(gone.load());
}


/* BEGIN partly sent */
/* The window in these tests: list_markers is held until it is let go and then
 * answered with `answerBytes` of text; lua_functions and the others at once. */
struct BigWindow
{
	std::atomic<bool> stop{ false }, letGo{ false }, holding{ false };
	std::atomic<int> runs{ 0 }, held{ 0 };
	size_t answerBytes = 1000000;
	std::thread thread;
	explicit BigWindow(size_t bytes) : answerBytes(bytes), thread([this] { run(); }) {}
	~BigWindow()
	{
		stop = true;
		thread.join();
	}
	void run()
	{
		uint64_t hold = 0;
		while (!stop.load())
		{
			uint64_t id = 0;
			const char *name = nullptr, *args = nullptr;
			if (hold == 0 && ce_mcp_pending() != 0 && ce_mcp_service(nullptr, nullptr, "{}", &id, &name, &args) == 1)
			{
				if (std::strcmp(name, "list_markers") == 0)
				{
					hold = id;
					held++;
					holding = true;
				}
				else
				{
					runs++;
					ce_mcp_answer(nullptr, id, "{\"ran\":true}", 0);
				}
			}
			if (hold != 0 && (letGo.load() || ce_mcp_cancelled(hold) == 1))
			{
				ce_mcp_answer(nullptr, hold, std::string(answerBytes, 'y').c_str(), 0);
				hold = 0;
				holding = false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
};

long long msSince(std::chrono::steady_clock::time_point t)
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count();
}

/* A large answer and a large request at once (2026-12-05): a call sent while
 * the link's reading thread needed the lock it held. The window could not
 * send its answer, and so did not read the request; each waited for the other
 * until the window gave up on its answer, and the call waited for it for ever.
 * Both must end here within 10 seconds, the request run once. Sizes from the
 * command line when given (to find the least that hold up). */
void largeBothWays(size_t answerBytes = 1000000, size_t requestBytes = 300000)
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	{
		BigWindow window(answerBytes);
		chimera::McpLink link;
		assert(!link.call("status", "{}").isError);
		const int before = window.runs.load();
		chimera::McpResult answer, request;
		std::atomic<bool> giveUp{ false }, aDone{ false }, bDone{ false };
		const auto began = std::chrono::steady_clock::now();
		std::thread a([&] { answer = link.call("list_markers", "{}", &giveUp); aDone = true; });
		assert(soon([&] { return window.holding.load(); }));
		std::atomic<int> sends{ 0 };
		chimera::mcpSendFaultForTests([&](const std::string &line) {
			/* as the large request goes, the large answer does */
			if (line.size() > requestBytes / 2 && sends++ == 0)
			{
				window.letGo = true;
				std::this_thread::sleep_for(std::chrono::milliseconds(200));
			}
			return false;
		}, nullptr);
		std::thread b([&] {
			request = link.call("lua_functions", "{\"search\":\"" + std::string(requestBytes, 'x') + "\"}", &giveUp);
			bDone = true;
		});
		while (msSince(began) < 10000 && !(aDone.load() && bDone.load())) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		const long long ms = msSince(began);
		const bool both = aDone.load() && bDone.load();
		giveUp = true;
		a.join();
		b.join();
		chimera::mcpSendFaultForTests(nullptr, nullptr);
		const chimera::McpResult next = link.call("status", "{}");
		std::fprintf(stderr, "a %zu-byte answer and a %zu-byte request at once: %s after %lld ms; the answer %s (%zu bytes), the request %s, run %d time(s); the next call %s\n",
			answerBytes, requestBytes, both ? "both ended" : "NOT BOTH ENDED", ms, answer.isError ? textOf(answer).substr(0, 60).c_str() : "came",
			answer.content.size(), request.isError ? textOf(request).substr(0, 60).c_str() : "answered", window.runs.load() - before,
			next.isError ? "REFUSED" : "answered");
		assert(both && !answer.isError && answer.content.size() > answerBytes && !request.isError && textOf(request) == "{\"ran\":true}");
		assert(window.runs.load() - before == 1 && !next.isError);   /* the request, once (status is the engine's own) */
	}
	ce_mcp_stop();
}

/* The answer to a request can be read before the request's send has
 * returned, as the link's lock is let go while it is sent: it is still taken
 * as the call's (2026-12-05). The send is held here until the window has
 * answered and the link has had time to read it. */
void answerBeforeItsSendReturns()
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	{
		BigWindow window(10);
		chimera::McpLink link;
		assert(!link.call("status", "{}").isError);
		const int before = window.runs.load();
		chimera::mcpAfterSendForTests([&](const std::string &line) {
			if (!has(line, "lua_functions")) return;
			soon([&] { return window.runs.load() > before; });
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
		});
		std::atomic<bool> giveUp{ false }, done{ false };
		chimera::McpResult r;
		const auto began = std::chrono::steady_clock::now();
		std::thread a([&] { r = link.call("lua_functions", "{}", &giveUp); done = true; });
		while (!done.load() && msSince(began) < 5000) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		const bool ended = done.load();
		giveUp = true;
		a.join();
		chimera::mcpAfterSendForTests(nullptr);
		std::fprintf(stderr, "an answer read before its send returned: %s after %lld ms: %s; run %d time(s)\n", ended ? "ended" : "NOT ENDED",
			msSince(began), textOf(r).substr(0, 80).c_str(), window.runs.load() - before);
		assert(ended && !r.isError && textOf(r) == "{\"ran\":true}" && window.runs.load() - before == 1);
	}
	ce_mcp_stop();
}

#ifndef _WIN32
/* Two calls that send large requests at the same time, while the window
 * cannot read them: each goes whole, one after the other, and both are run
 * (2026-12-05). The window is kept from reading by a large answer that the
 * link does not read until both requests have begun to go. */
void twoLargeRequestsAtOnce()
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	{
		BigWindow window(1000000);
		std::atomic<bool> armed{ false }, readerHeld{ false };
		std::atomic<int> starting{ 0 };
		chimera::pipePointForTests([&](const char *point) {
			if (!armed.load() || std::strcmp(point, "client-read") != 0 || readerHeld.exchange(true)) return;
			const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
			while (starting.load() < 2 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(2));
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
		});
		chimera::mcpSendFaultForTests([&](const std::string &line) {
			if (line.size() > 100000) starting++;
			return false;
		}, nullptr);
		chimera::McpLink link;
		assert(!link.call("status", "{}").isError);
		const int before = window.runs.load();
		std::atomic<bool> giveUp{ false };
		std::atomic<int> done{ 0 };
		chimera::McpResult large, r[2];
		std::thread a([&] { large = link.call("list_markers", "{}", &giveUp); done++; });
		assert(soon([&] { return window.holding.load(); }));
		armed = true;
		window.letGo = true;
		/* the link's reading thread is held, and the window is sending what it cannot finish */
		assert(soon([&] { return readerHeld.load(); }));
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		const auto one = [&](int which) {
			r[which] = link.call("lua_functions", "{\"search\":\"" + std::string(300000, which == 0 ? 'x' : 'z') + "\"}", &giveUp);
			done++;
		};
		const auto began = std::chrono::steady_clock::now();
		std::thread b(one, 0), c(one, 1);
		while (done.load() < 3 && msSince(began) < 10000) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		const bool all = done.load() == 3;
		giveUp = true;
		a.join();
		b.join();
		c.join();
		armed = false;
		chimera::pipePointForTests(nullptr);
		chimera::mcpSendFaultForTests(nullptr, nullptr);
		std::fprintf(stderr, "two large requests at once: %s after %lld ms (begun %d): %s / %s; run %d time(s); the large answer %zu bytes\n",
			all ? "all ended" : "NOT ALL ENDED", msSince(began), starting.load(), textOf(r[0]).substr(0, 60).c_str(),
			textOf(r[1]).substr(0, 60).c_str(), window.runs.load() - before, large.content.size());
		assert(all && starting.load() == 2 && !large.isError && large.content.size() > 1000000);
		assert(textOf(r[0]) == "{\"ran\":true}" && textOf(r[1]) == "{\"ran\":true}" && window.runs.load() - before == 2);
	}
	ce_mcp_stop();
}
#endif

/* A cancelled call whose large answer comes later: it is read and thrown
 * away, and holds up nothing. */
void largeAnswerCancelled()
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	{
		BigWindow window(1000000);
		chimera::McpLink link;
		std::atomic<bool> giveUp{ false };
		chimera::McpResult r;
		std::thread a([&] { r = link.call("list_markers", "{}", &giveUp); });
		assert(soon([&] { return window.holding.load(); }));
		giveUp = true;   /* the window answers it, a megabyte, as it is told of the cancel */
		a.join();
		const auto began = std::chrono::steady_clock::now();
		const chimera::McpResult next = link.call("status", "{}");
		std::fprintf(stderr, "a cancelled call's large answer: %s; the next call %s after %lld ms\n", textOf(r).substr(0, 40).c_str(),
			next.isError ? "REFUSED" : "answered", msSince(began));
		assert(r.isError && has(textOf(r), "cancelled") && !next.isError && msSince(began) < 3000);
	}
	ce_mcp_stop();
}

/* A call before the greeting is not run, and is told why (2026-12-05) */
void callBeforeGreeting()
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	const uint64_t from = ce_mcp_log_total();
	{
		BigWindow window(10);
		chimera::PipeClient raw;
		std::string connectError, line;
		assert(raw.connect(connectError));
		assert(raw.send("{\"id\":5,\"tool\":\"status\",\"arguments\":{}}"));
		std::string five;
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
		while (five.empty() && std::chrono::steady_clock::now() < until)
			if (raw.wait(20, line) == PipeEvent::Line && has(line, "\"id\":5")) five = line;
		std::fprintf(stderr, "a call before the greeting: %s\n", five.substr(0, 200).c_str());
		assert(has(five, "\"isError\":true") && has(five, "before the greeting") && window.runs.load() == 0);
		/* logged once the answer has gone whole, which may be after it is read */
		assert(soon([&] { return logged(from, "status  ->  NOT RUN: it came before the greeting") == 1; }) && logged(from, "status {}  ->  {") == 0);
		/* greeted, it is run */
		assert(raw.send("{\"hello\":\"Raw\"}") && raw.send("{\"id\":6,\"tool\":\"status\",\"arguments\":{}}"));
		std::string six;
		while (six.empty() && std::chrono::steady_clock::now() < until + std::chrono::seconds(3))
			if (raw.wait(20, line) == PipeEvent::Line && has(line, "\"id\":6") && has(line, "\"content\"")) six = line;
		assert(has(six, "machine_open") && has(six, "\"isError\":false"));
	}
	ce_mcp_stop();
}

#ifndef _WIN32
/* An answer the client does not read is not waited on for ever (2026-12-05):
 * the link's reading thread is held, the window gives up on its megabyte
 * after 5 seconds, drops the connection and does not log the call as
 * answered; the call is told that whether it finished is not known, and the
 * next call is run on a new connection. */
void answerNotRead()
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	const uint64_t from = ce_mcp_log_total();
	{
		BigWindow window(1000000);
		std::atomic<bool> armed{ false }, blocked{ false };
		chimera::pipePointForTests([&](const char *point) {
			if (!armed.load() || std::strcmp(point, "client-read") != 0 || blocked.exchange(true)) return;
			const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (logged(from, "NOT ANSWERED") == 0 && std::chrono::steady_clock::now() < until)
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
		});
		chimera::McpLink link;
		assert(!link.call("status", "{}").isError);
		std::atomic<bool> giveUp{ false }, done{ false };
		chimera::McpResult r;
		const auto began = std::chrono::steady_clock::now();
		std::thread a([&] { r = link.call("list_markers", "{}", &giveUp); done = true; });
		assert(soon([&] { return window.holding.load(); }));
		armed = true;
		window.letGo = true;
		while (!done.load() && msSince(began) < 14000) std::this_thread::sleep_for(std::chrono::milliseconds(5));
		const bool ended = done.load();
		giveUp = true;
		a.join();
		armed = false;
		chimera::pipePointForTests(nullptr);
		const chimera::McpResult next = link.call("status", "{}");
		std::fprintf(stderr, "an answer not read: %s after %lld ms: %s; the next call %s\n", ended ? "ended" : "NOT ENDED", msSince(began),
			textOf(r).substr(0, 110).c_str(), next.isError ? "REFUSED" : "answered");
		for (uint64_t i = from; i < ce_mcp_log_total(); i++) std::fprintf(stderr, "    log: %.120s\n", ce_mcp_log_line(i));
		assert(ended && r.isError && has(textOf(r), "Whether it finished is not known"));
		assert(logged(from, "list_markers {}  ->  NOT ANSWERED") == 1 && logged(from, "list_markers {}  ->  yyy") == 0);
		assert(logged(from, "was dropped: an answer could not be sent") == 1 && !next.isError && logged(from, "the agent's program is") == 2);
	}
	ce_mcp_stop();
}

/* What a dropped connection sends next is not run: its write end still
 * feeds the window's pipe, which takes it for a new connection's
 * (2026-12-05). */
void droppedConnectionsNextCall()
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	const uint64_t from = ce_mcp_log_total();
	{
		BigWindow window(1000000);
		window.letGo = true;
		chimera::PipeClient raw;
		std::string connectError, line;
		assert(raw.connect(connectError) && raw.send("{\"hello\":\"Raw\"}") && raw.send("{\"id\":1,\"tool\":\"list_markers\",\"arguments\":{}}"));
		/* it does not read: the window gives up on its answer */
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (logged(from, "was dropped: an answer could not be sent") == 0 && std::chrono::steady_clock::now() < until)
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		assert(logged(from, "was dropped: an answer could not be sent") == 1);
		const int runsBefore = window.runs.load();
		assert(raw.send("{\"id\":7,\"tool\":\"status\",\"arguments\":{}}"));
		std::string seven;
		const auto more = std::chrono::steady_clock::now() + std::chrono::seconds(3);
		while (seven.empty() && std::chrono::steady_clock::now() < more)
		{
			const PipeEvent e = raw.wait(20, line);
			if (e == PipeEvent::Line && has(line, "\"id\":7")) seven = line.substr(line.rfind("{\"id\":7"));
		}
		std::fprintf(stderr, "a dropped connection's next call: %s\n", seven.substr(0, 200).c_str());
		assert(has(seven, "\"isError\":true") && has(seven, "before the greeting") && window.runs.load() == runsBefore);
		assert(soon([&] { return logged(from, "status  ->  NOT RUN: it came before the greeting") == 1; }));
	}
	ce_mcp_stop();
}

/* A greeting begins on a line of its own (2026-12-05): a request the last
 * connection could not send whole is left in the pipe, cut off at the pipe's
 * size, and the greeting would be read as the rest of its line. The window
 * here reads as Chimera does, a line at a time, each as JSON, and reads
 * nothing while the large request is sent. */
void greetingAfterAPart()
{
	std::atomic<int> opens{ 0 };
	chimera::pipePointForTests([&](const char *point) { if (std::strcmp(point, "client-open") == 0) opens++; });
	chimera::PipeServer window;
	std::string openError;
	assert(window.open(openError));
	std::atomic<bool> done{ false }, reading{ true };
	std::atomic<int> greetings{ 0 }, requests{ 0 }, unread{ 0 };
	std::thread answering([&] {
		std::string line;
		while (!done.load())
		{
			if (!reading.load())
			{
				/* until the link has the pipe open again, after giving up on its send */
				if (opens.load() >= 2) reading = true;
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
				continue;
			}
			if (window.wait(20, line) != PipeEvent::Line) continue;
			cJSON *message = cJSON_Parse(line.c_str());
			const cJSON *hello = cJSON_GetObjectItemCaseSensitive(message, "hello");
			const cJSON *tool = cJSON_GetObjectItemCaseSensitive(message, "tool");
			const cJSON *id = cJSON_GetObjectItemCaseSensitive(message, "id");
			if (cJSON_IsString(hello))
			{
				greetings++;
				window.send(greetingAnswer(greetingOf(line)));
			}
			else if (cJSON_IsString(tool) && cJSON_IsNumber(id))
			{
				const bool large = std::strcmp(tool->valuestring, "lua_functions") == 0;
				if (large) requests++;
				window.send("{\"id\":" + std::to_string(static_cast<long long>(id->valuedouble)) +
					",\"content\":[{\"type\":\"text\",\"text\":\"ran\"}],\"isError\":false}");
				/* the next one is large: not read until the link gives up on it */
				if (!large && greetings.load() == 1) reading = false;
			}
			else if (!line.empty()) unread++;
			cJSON_Delete(message);
		}
	});
	{
		chimera::McpLink link;
		assert(!link.call("status", "{}").isError);
		const auto began = std::chrono::steady_clock::now();
		const chimera::McpResult r = link.call("lua_functions", "{\"search\":\"" + std::string(300000, 'x') + "\"}");
		std::fprintf(stderr, "a greeting after part of a request: %s after %lld ms (greetings %d, the request run %d time(s), lines not read %d)\n",
			r.isError ? textOf(r).substr(0, 80).c_str() : "answered", msSince(began), greetings.load(), requests.load(), unread.load());
		assert(!r.isError && textOf(r) == "ran" && greetings.load() == 2 && requests.load() == 1 && unread.load() == 1);
	}
	done = true;
	answering.join();
	window.close();
	chimera::pipePointForTests(nullptr);
}
#endif

/* A window that reads a line at a time, as every Chimera has, skips the
 * empty line before a greeting and answers the greeting (2026-12-05). */
void emptyLineBeforeAGreeting()
{
	chimera::PipeServer window;
	std::string openError;
	assert(window.open(openError));
	std::atomic<bool> done{ false };
	std::atomic<int> lines{ 0 }, empty{ 0 };
	std::thread answering([&] {
		std::string line;
		while (!done.load())
		{
			if (window.wait(20, line) != PipeEvent::Line) continue;
			lines++;
			if (line.empty()) empty++;
			/* as one from before ids: the greeting answered without one */
			if (has(line, "\"hello\"")) window.send("{\"hello\":\"chimera\",\"build\":\"olderwindow02\"}");
			else if (has(line, "\"tool\"")) window.send("{\"id\":1,\"content\":[{\"type\":\"text\",\"text\":\"ran\"}],\"isError\":false}");
		}
	});
	{
		chimera::McpLink link;
		const chimera::McpResult r = link.call("status", "{}");
		assert(!r.isError && textOf(r) == "ran" && empty.load() == 1 && lines.load() == 3);
	}
	done = true;
	answering.join();
	window.close();
}
/* END partly sent */

} // namespace

/* A raw client greets as chimera-mcp does, and reads the greeting's answer
 * before it sends a call. That answer carries every tool's definition and is
 * larger than a FIFO holds on macOS (its buffer starts at 16 KB; Linux's is
 * 64 KB): a client that does not read it holds the server's thread on
 * sending it, and is dropped after 5 seconds, its call with it. chimera-mcp
 * reads it. */
static bool greetRaw(chimera::PipeClient &raw, const std::string &name)
{
	if (!raw.send("{\"hello\":\"" + name + "\"}")) return false;
	std::string line;
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (std::chrono::steady_clock::now() < until)
		if (raw.wait(20, line) == PipeEvent::Line && has(line, "\"hello\":\"chimera\""))
		{
			std::fprintf(stderr, "the greeting's answer: %zu bytes\n", line.size());
			return true;
		}
	return false;
}

/* Issue 808: a call the window held for a chimera-mcp that went away (its
 * process ended mid-call) kept the window busy, and so every call of the next
 * chimera-mcp waited 25 seconds and was told "Chimera is busy ... A dialog may
 * be open". The window was never told that nobody waited for the held call:
 * the server forgot it when the connection ended. Now it is marked as no
 * longer waited for (ce_mcp_cancelled), so the window lets go of a call that
 * only reads, and the next chimera-mcp's call runs at once. */
void helperGoneMidCall()
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	const uint64_t from = ce_mcp_log_total();
	{
		HoldingWindow window;
		{
			/* the chimera-mcp whose process ends while its call is held */
			chimera::PipeClient gone;
			std::string connectError;
			assert(gone.connect(connectError));
			assert(greetRaw(gone, "Gone Agent 1.0") && gone.send("{\"id\":1,\"tool\":\"list_markers\",\"arguments\":{}}"));
			assert(soon([&] { return window.held.load() == 1; }));
			gone.close();
		}
		chimera::McpLink next;
		next.setClient("Next Agent 1.0");
		std::atomic<bool> giveUp{ false }, done{ false };
		chimera::McpResult r;
		const auto began = std::chrono::steady_clock::now();
		std::thread call([&] { r = next.call("status", "{}", &giveUp); done = true; });
		/* given 5 seconds; it used to be answered "busy" after 25 */
		const bool soonDone = soon([&] { return done.load(); });
		giveUp = true;
		call.join();
		std::fprintf(stderr, "a call after a chimera-mcp went mid-call: %s after %lld ms: %s\n", soonDone ? "answered" : "NOT ANSWERED",
			msSince(began), textOf(r).substr(0, 160).c_str());
		for (uint64_t i = from; i < ce_mcp_log_total(); i++) std::fprintf(stderr, "    log: %.150s\n", ce_mcp_log_line(i));
		assert(soonDone && !r.isError && has(textOf(r), "\"machine_open\":false"));
		assert(window.cancelled.load() == 1 && window.held.load() == 1);
		assert(logged(from, "list_markers  ->  its agent's program has gone") == 1);
		assert(logged(from, "list_markers {}  ->  not answered: the agent that asked has gone") == 1);
	}
	ce_mcp_stop();
}

/* Issue 808: what a call that waits is told says what holds Chimera. A call
 * the window still runs for a chimera-mcp that went (one that changes
 * something runs to its end) is named, not "a dialog may be open". */
void busyNamesTheHeldCall()
{
	chimera::mcpBusyLimitsForTests(300, 100);
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	{
		HoldingWindow window;
		window.deaf = true;
		{
			chimera::PipeClient gone;
			std::string connectError;
			assert(gone.connect(connectError));
			assert(greetRaw(gone, "Gone Agent 1.0") && gone.send("{\"id\":1,\"tool\":\"list_markers\",\"arguments\":{}}"));
			assert(soon([&] { return window.held.load() == 1; }));
			gone.close();
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(400));
		chimera::McpLink next;
		std::atomic<bool> giveUp{ false }, done{ false };
		chimera::McpResult r;
		std::thread call([&] { r = next.call("status", "{}", &giveUp); done = true; });
		const bool soonDone = soon([&] { return done.load(); });
		giveUp = true;
		call.join();
		std::fprintf(stderr, "a call behind a held call of a chimera-mcp that went: %s\n", textOf(r).c_str());
		assert(soonDone && r.isError && has(textOf(r), "still running list_markers (asked by an agent's program that has since gone), which began"));
		assert(!has(textOf(r), "dialog"));
		/* once the window answers it, calls run again */
		window.letGo = true;
		const chimera::McpResult after = next.call("status", "{}");
		assert(!after.isError && has(textOf(after), "\"machine_open\":false"));
	}
	ce_mcp_stop();
	chimera::mcpBusyLimitsForTests(10000, 1000);
}

/* Issue 808: chimera-mcp's input ends (the agent's program closed it, or
 * went) while the window holds a call. The calls still running are given
 * some time (10 seconds; less here) and their answers written, as a program
 * may close its side and still read; a call still running after that is
 * cancelled, so the window lets go and chimera-mcp ends. Before, it waited
 * for them without end, and a call the window never answered kept it
 * running, and connected, for ever: the next chimera-mcp was refused, as
 * another agent. */
void inputEndsWhileHeld()
{
	const char *error = nullptr;
	assert(ce_mcp_start(&error) == 1);
	{
		HoldingWindow window;
		chimera::McpLink link;
		const auto serve = [&](Written &out) {
			return std::make_unique<chimera::McpServer>([&](const std::string &tool, const std::string &arguments,
				const std::atomic<bool> &cancelled) { return link.call(tool, arguments, &cancelled); },
				[&out](const std::string &line) { out.add(line); }, nullptr);
		};
		/* a call the window answers within the time given is answered, and not cancelled */
		{
			Written out;
			auto server = serve(out);
			server->line(toolCall(1, "list_markers"));
			assert(soon([&] { return window.held.load() == 1; }));
			server->setGraceOnEnd(3000);
			std::atomic<bool> ended{ false };
			std::thread closing([&] { server.reset(); ended = true; });
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			window.letGo = true;
			const bool endedSoon = soon([&] { return ended.load(); });
			closing.join();
			window.letGo = false;
			Said s;
			const bool answered = out.answer("1", 0, s) && !s.isError;
			std::fprintf(stderr, "the input ended, and the call was answered in the time given: %s, %s, the window told: %d\n",
				endedSoon ? "ended" : "DID NOT END", answered ? "answer written" : "NO ANSWER", window.cancelled.load());
			assert(endedSoon && answered && window.cancelled.load() == 0);
		}
		/* a call still held after the time given is cancelled, and the window lets go */
		{
			Written out;
			auto server = serve(out);
			server->line(toolCall(1, "list_markers"));
			assert(soon([&] { return window.held.load() == 2; }));
			server->setGraceOnEnd(500);
			std::atomic<bool> ended{ false };
			std::thread closing([&] { server.reset(); ended = true; });
			const bool endedSoon = soon([&] { return ended.load(); });
			const bool told = soon([&] { return window.cancelled.load() == 1; });
			/* so that the test ends either way */
			window.letGo = true;
			closing.join();
			std::fprintf(stderr, "the input ended while a call was held: %s, the window told: %d\n", endedSoon ? "ended" : "DID NOT END",
				window.cancelled.load());
			assert(endedSoon && told);
			Said s;
			assert(!out.answer("1", 0, s));
		}
	}
	ce_mcp_stop();
}

/* Issue 897: headless chimera-mcp bounds and visibility.
 * Verifies:
 *   1. tools/list includes optional timeout_ms only in windowless mode, and
 *      invalid timeout_ms values are rejected cleanly;
 *   2. mid-call notifications/cancelled stops a running multi-frame call and
 *      leaves the server usable for subsequent calls;
 *   3. default requestTimeoutMs and per-call timeout_ms overrides (including
 *      timeout_ms: 0 disabling the default) return structured timeout errors
 *      with tool, stage, frame, target_frame, elapsed_ms, and recoverable: true;
 *   4. stallTimeoutMs does not fire while frames keep advancing, and fires
 *      with error: "stall" once frame progress stops;
 *   5. notifications/progress includes live stage and frame/target_frame, and
 *      heartbeatMs writes periodic lines to the log sink;
 *   6. status answers immediately while busy with live progress;
 *   7. an uninterruptible single-frame wedge escalates, marks wedged, returns
 *      recoverable: false, refuses later calls with error: "wedged", answers
 *      status with wedged: true, and destroys cleanly without hanging. */
static void headlessBounds()
{
	/* 1. Schema advertisement of timeout_ms: headless only */
	{
		const chimera::McpExecutor noop = [](const std::string &, const std::string &) { return chimera::McpResult{}; };
		chimera::mcpSetLocal(false);
		cJSON *w = reply("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}", noop);
		const cJSON *wTools = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(w, "result"), "tools");
		const cJSON *wFirst = cJSON_GetArrayItem(wTools, 0);
		const cJSON *wProps = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(wFirst, "inputSchema"), "properties");
		assert(cJSON_GetObjectItemCaseSensitive(wProps, "timeout_ms") == nullptr);
		cJSON_Delete(w);

		chimera::mcpSetLocal(true);
		cJSON *l = reply("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}", noop);
		const cJSON *lTools = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(l, "result"), "tools");
		assert(cJSON_GetArraySize(lTools) > 0);
		for (int i = 0; i < cJSON_GetArraySize(lTools); i++)
		{
			const cJSON *t = cJSON_GetArrayItem(lTools, i);
			const cJSON *props = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(t, "inputSchema"), "properties");
			const cJSON *tm = cJSON_GetObjectItemCaseSensitive(props, "timeout_ms");
			assert(cJSON_IsObject(tm));
		}
		cJSON_Delete(l);
	}

	auto runMcpTool = [](chimera::McpServer &server, int id, const char *tool, const char *argsJson, const char *extra = "") {
		server.line("{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) + ",\"method\":\"tools/call\",\"params\":{\"name\":\""
			+ tool + "\",\"arguments\":" + argsJson + extra + "}}");
	};

	/* 2-6: cooperative cancel, request timeout, timeout_ms override & disable,
	 * stall watchdog, enriched notifications/progress, heartbeat, and busy status */
	{
		std::mutex logLock;
		std::vector<std::string> logs;
		std::atomic<bool> holdFast{ false };
		std::atomic<int> cancelObserved{ 0 };
		std::atomic<bool> allowStall{ false };

		chimera::McpLocalOptions opts;
		opts.requestTimeoutMs = 400;
		opts.stallTimeoutMs = 250;
		opts.heartbeatMs = 80;
		opts.forceStopGraceMs = 150;

		chimera::McpLocalHost host(opts,
			[&](const std::string &tool, const std::string &args, chimera::McpLocalControl &ctrl) -> chimera::McpResult {
				if (tool == "status")
				{
					chimera::McpResult r;
					r.content = chimera::mcpTextContent("{\"machine_open\":true,\"busy\":false}");
					return r;
				}
				if (tool == "seek")
				{
					/* Steadily advances frames unless allowStall is set. */
					ctrl.setStage("seeking", 100, 300);
					int64_t f = 100;
					while (!ctrl.stopped() && f < 300)
					{
						if (!allowStall.load())
						{
							f += 2;
							ctrl.noteFrame(f, 300);
						}
						std::this_thread::sleep_for(std::chrono::milliseconds(15));
					}
					if (ctrl.stopped())
					{
						if (ctrl.stopReason.load() == static_cast<int>(chimera::McpStopReason::Cancelled)) cancelObserved++;
						return chimera::mcpError("stopped");
					}
					chimera::McpResult r;
					r.content = chimera::mcpTextContent("{\"frame\":300}");
					return r;
				}
				if (tool == "load_branch")
				{
					/* Advances frames for ~600 ms so timeout_ms: 0 can succeed while default 400 ms times out. */
					ctrl.setStage("seeking to branch frame", 2200, 3370);
					for (int step = 0; step < 30 && !ctrl.stopped(); step++)
					{
						ctrl.noteFrame(2200 + step * 10, 3370);
						std::this_thread::sleep_for(std::chrono::milliseconds(20));
					}
					if (ctrl.stopped()) return chimera::mcpError("stopped");
					chimera::McpResult r;
					r.content = chimera::mcpTextContent("{\"frame\":3370,\"ok\":true}");
					return r;
				}
				(void)args;
				chimera::McpResult r;
				r.content = chimera::mcpTextContent("{\"ok\":true}");
				return r;
			},
			[&](const std::string &line) {
				std::lock_guard<std::mutex> hold(logLock);
				logs.push_back(line);
			});

		Written out;
		chimera::McpServer server(
			[&](const std::string &tool, const std::string &args, const std::atomic<bool> &cancelled) {
				return host.call(tool, args, cancelled);
			},
			[&](const std::string &line) { out.add(line); }, nullptr);
		server.setProgressEvery(70);
		server.setProgressMessage([&](const std::string &tool, long long secs) {
			return host.progressMessage(tool, secs);
		});

		Said s;
		/* Invalid timeout_ms rejected cleanly */
		runMcpTool(server, 1, "status", "{\"timeout_ms\":-5}");
		assert(out.answer("1", 1000, s) && s.isError && has(s.text, "timeout_ms"));
		runMcpTool(server, 2, "status", "{\"timeout_ms\":\"fast\"}");
		assert(out.answer("2", 1000, s) && s.isError && has(s.text, "timeout_ms"));

		/* Default timeout (400 ms) on load_branch + immediate busy status + enriched progress + heartbeat */
		runMcpTool(server, 10, "load_branch", "{\"number\":1}", ",\"_meta\":{\"progressToken\":\"lb1\"}");
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		const auto statusStart = std::chrono::steady_clock::now();
		runMcpTool(server, 11, "status", "{}");
		assert(out.answer("11", 500, s) && !s.isError);
		const auto statusMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - statusStart).count();
		assert(statusMs < 400);
		assert(has(s.text, "\"busy\":true") && has(s.text, "\"wedged\":false")
			&& has(s.text, "\"tool\":\"load_branch\"") && has(s.text, "\"stage\":\"seeking to branch frame\"")
			&& has(s.text, "\"target_frame\":3370"));

		assert(out.progressFor("lb1", 1000));
		{
			std::lock_guard<std::mutex> hold(out.lock);
			bool richProgress = false;
			for (const std::string &l : out.lines)
				if (has(l, "\"progressToken\":\"lb1\"") && has(l, "seeking to branch frame") && has(l, "/3370")) richProgress = true;
			assert(richProgress);
		}

		assert(out.answer("10", 2000, s) && s.isError);
		assert(has(s.text, "\"error\":\"timeout\"") && has(s.text, "\"tool\":\"load_branch\"")
			&& has(s.text, "\"stage\":\"seeking to branch frame\"") && has(s.text, "\"target_frame\":3370")
			&& has(s.text, "\"recoverable\":true"));

		/* Heartbeat and timeout lines reached stderr sink */
		{
			std::lock_guard<std::mutex> hold(logLock);
			bool sawHeartbeat = false, sawTimeoutLog = false;
			for (const std::string &l : logs)
			{
				if (has(l, "seeking to branch frame") && has(l, "elapsed")) sawHeartbeat = true;
				if (has(l, "timeout in load_branch")) sawTimeoutLog = true;
			}
			assert(sawHeartbeat && sawTimeoutLog);
		}

		/* Per-call timeout_ms: 0 disables server default (400 ms) so ~600 ms load_branch finishes! */
		runMcpTool(server, 12, "load_branch", "{\"number\":1,\"timeout_ms\":0}");
		assert(out.answer("12", 2500, s) && !s.isError && has(s.text, "\"frame\":3370"));

		/* Per-call timeout_ms shorter than server default aborts early */
		runMcpTool(server, 13, "seek", "{\"frame\":300,\"timeout_ms\":120}");
		assert(out.answer("13", 1500, s) && s.isError && has(s.text, "\"error\":\"timeout\"")
			&& has(s.text, "\"tool\":\"seek\"") && has(s.text, "\"recoverable\":true"));

		/* Mid-call notifications/cancelled stops running seek cleanly with no answer sent */
		runMcpTool(server, 14, "seek", "{\"frame\":300,\"timeout_ms\":0}");
		std::this_thread::sleep_for(std::chrono::milliseconds(80));
		server.line(cancelOf(14));
		assert(soon([&] { return cancelObserved.load() == 1; }));
		assert(!out.answer("14", 150, s));
		/* Session stays usable right after cancel */
		runMcpTool(server, 15, "status", "{}");
		assert(out.answer("15", 1000, s) && !s.isError && has(s.text, "\"busy\":false"));

		/* Frame-stall watchdog: trips when frames stop advancing, even with timeout_ms: 0 */
		allowStall = true;
		runMcpTool(server, 16, "seek", "{\"frame\":300,\"timeout_ms\":0}");
		assert(out.answer("16", 2000, s) && s.isError && has(s.text, "\"error\":\"stall\"")
			&& has(s.text, "\"tool\":\"seek\"") && has(s.text, "\"recoverable\":true"));
		allowStall = false;
		/* Still usable after recoverable stall */
		runMcpTool(server, 17, "status", "{}");
		assert(out.answer("17", 1000, s) && !s.isError && has(s.text, "\"busy\":false"));
		(void)holdFast;
	}

	/* 7. Single-frame uninterruptible wedge: escalates, returns recoverable: false,
	 *    refuses later calls with error: "wedged", answers status with wedged: true,
	 *    and destroys McpLocalHost without hanging! */
	{
		std::mutex logLock;
		std::vector<std::string> logs;
		std::mutex releaseLock;
		std::condition_variable releaseCv;
		bool releaseWedge = false;

		chimera::McpLocalOptions opts;
		opts.requestTimeoutMs = 150;
		opts.forceStopGraceMs = 80;

		{
			chimera::McpLocalHost host(opts,
				[&](const std::string &tool, const std::string &, chimera::McpLocalControl &ctrl) -> chimera::McpResult {
					ctrl.setStage("stuck inside single frame", 42, 100);
					/* Deliberately ignores ctrl.stopped() to simulate a core wedged inside one FrameAdvance. */
					std::unique_lock<std::mutex> hold(releaseLock);
					releaseCv.wait_for(hold, std::chrono::seconds(5), [&] { return releaseWedge; });
					chimera::McpResult r;
					r.content = chimera::mcpTextContent("{\"never\":true}");
					return r;
				},
				[&](const std::string &line) {
					std::lock_guard<std::mutex> hold(logLock);
					logs.push_back(line);
				});

			Written out;
			chimera::McpServer server(
				[&](const std::string &tool, const std::string &args, const std::atomic<bool> &cancelled) {
					return host.call(tool, args, cancelled);
				},
				[&](const std::string &line) { out.add(line); }, nullptr);

			Said s;
			runMcpTool(server, 20, "seek", "{\"frame\":100}");
			assert(out.answer("20", 2000, s) && s.isError);
			assert(has(s.text, "\"error\":\"timeout\"") && has(s.text, "\"recoverable\":false")
				&& has(s.text, "Restart chimera-mcp"));
			assert(host.isWedged());

			/* Status still answers immediately and reports wedged: true */
			runMcpTool(server, 21, "status", "{}");
			assert(out.answer("21", 500, s) && !s.isError && has(s.text, "\"busy\":true") && has(s.text, "\"wedged\":true"));

			/* Later non-status calls are refused immediately with error: "wedged" */
			runMcpTool(server, 22, "seek", "{\"frame\":50}");
			assert(out.answer("22", 500, s) && s.isError && has(s.text, "\"error\":\"wedged\"") && has(s.text, "\"recoverable\":false"));

			{
				std::lock_guard<std::mutex> hold(logLock);
				bool sawWedgeLog = false;
				for (const std::string &l : logs) if (has(l, "WEDGED:")) sawWedgeLog = true;
				assert(sawWedgeLog);
			}
			/* Destroying server + host MUST return promptly even while the wedged thread is still blocked! */
		}

		/* Unblock the detached test thread cleanly before stack locals leave scope */
		{
			std::lock_guard<std::mutex> hold(releaseLock);
			releaseWedge = true;
		}
		releaseCv.notify_all();
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
	}

	chimera::mcpSetLocal(false);
}

/* Replies are valid UTF-8 (2026-10-18): valid text passes untouched, and each
 * byte that does not begin or continue a sequence becomes U+FFFD. */
static void repliesAreValidUtf8()
{
	const std::string kept = "plain, caf\xC3\xA9, \xE2\x82\xAC, \xF0\x9F\x8E\xAE";
	assert(chimera::mcpValidUtf8(kept) == kept);
	const std::string fffd = "\xEF\xBF\xBD";
	assert(chimera::mcpValidUtf8("a\xFF" "b") == "a" + fffd + "b");
	assert(chimera::mcpValidUtf8("cut \xC3") == "cut " + fffd);                 /* a character cut short */
	assert(chimera::mcpValidUtf8("\xC0\xAF") == fffd + fffd);                 /* overlong */
	assert(chimera::mcpValidUtf8("\xED\xA0\x80") == fffd + fffd + fffd);     /* a surrogate */
	assert(chimera::mcpValidUtf8("\xF4\x90\x80\x80") == fffd + fffd + fffd + fffd);   /* past U+10FFFF */
}

int main(int argc, char **argv)
{
	if (argc > 1 && std::strcmp(argv[1], "--greeting-ids") == 0)
	{
		for (int i = 0; i < 3; i++) std::printf("%s\n", chimera::mcpGreetingId().c_str());
		return 0;
	}
	/* the greeting's tests are a meson test of their own (engine_mcp_greetings) */
	const bool greetings = argc > 1 && std::strcmp(argv[1], "--greetings") == 0;
	/* lines sent in part: a meson test of their own (engine_mcp_partly_sent) */
	const bool partly = argc > 1 && std::strcmp(argv[1], "--partly-sent") == 0;
	/* calls nobody waits for any more (issue 808): engine_mcp_let_go */
	const bool letGo = argc > 1 && std::strcmp(argv[1], "--let-go") == 0;
	/* headless timeout, stall watchdog, heartbeat, mid-call cancel, busy status (issue 897) */
	const bool headless = argc > 1 && std::strcmp(argv[1], "--headless-bounds") == 0;
	repliesAreValidUtf8();
#ifndef _WIN32
	/* An assertion that fails ends the test through abort(), and a core dump
	 * is written first. On a machine that hands core dumps to another program
	 * (WSL does) that took over a minute, during which the failed test looked
	 * like a test that hangs. No dump is wanted from a test. */
	const struct rlimit none = { 0, 0 };
	setrlimit(RLIMIT_CORE, &none);
#endif
	/* a pipe of this test's own, so a Chimera the same user is running is
	 * neither disturbed nor in the way */
	chimera::pipeNameSuffixForTests("-test-" + std::to_string(static_cast<long>(getpid())));
	if (partly)
	{
		/* sizes given: only the two at once, for finding the least that hold up */
		if (argc > 3)
		{
			largeBothWays(static_cast<size_t>(std::atoll(argv[2])), static_cast<size_t>(std::atoll(argv[3])));
			return 0;
		}
		/* one by its name, when given */
		const std::string only = argc > 2 ? argv[2] : "";
		const auto run = [&](const char *name, void (*test)()) { if (only.empty() || only == name) test(); };
		run("largeBothWays", [] { largeBothWays(); });
		run("largeAnswerCancelled", largeAnswerCancelled);
		run("answerBeforeItsSendReturns", answerBeforeItsSendReturns);
		run("callBeforeGreeting", callBeforeGreeting);
		run("emptyLineBeforeAGreeting", emptyLineBeforeAGreeting);
#ifndef _WIN32
		run("twoLargeRequestsAtOnce", twoLargeRequestsAtOnce);
		run("answerNotRead", answerNotRead);
		run("droppedConnectionsNextCall", droppedConnectionsNextCall);
		run("greetingAfterAPart", greetingAfterAPart);
#endif
		std::printf("test_mcp --partly-sent: ok\n");
		return 0;
	}
	if (letGo)
	{
		/* one by its name, when given */
		const std::string only = argc > 2 ? argv[2] : "";
		const auto run = [&](const char *name, void (*test)()) { if (only.empty() || only == name) test(); };
		run("helperGoneMidCall", helperGoneMidCall);
		run("busyNamesTheHeldCall", busyNamesTheHeldCall);
		run("inputEndsWhileHeld", inputEndsWhileHeld);
		std::printf("test_mcp --let-go: ok\n");
		return 0;
	}
	if (headless)
	{
		headlessBounds();
		std::printf("test_mcp --headless-bounds: ok\n");
		return 0;
	}
	if (greetings)
	{
#ifndef _WIN32
		/* the orders of reaching the window again, each with a greeting's
		 * answer left over: with the last greeting's id, as to an older
		 * client, and two. Held, the link used to be told that the call was
		 * not run, and the window ran it. */
		for (const char *order : { "refused", "not sent", "old answer", "old answer, held" })
		{
			const std::string first = "{\"hello\":\"chimera\",\"greeting\":\"$FIRST\"}", older = "{\"hello\":\"chimera\",\"greeting\":\"\"}";
			reachedWhileItLeaves(order, first.c_str());
			reachedWhileItLeaves(order, older.c_str());
			reachedWhileItLeaves(order, (older + "\n" + first).c_str());
		}
		windowStartedMeanwhile();
#endif
		greetingIds(argv[0]);
		greetingAnswers();
		std::printf("test_mcp --greetings: ok\n");
		return 0;
	}
	thePipe();
	theProtocol();
	theServer();
	theBuilds();
	theListing();
	theToolsOff();
	slowCalls();
	aCallThatEnds();
	aCallBesideOneThatEnds();
	closedByAnotherThread();
	twoFailedSends();
#ifndef _WIN32
	reachedWhileItLeaves("refused");
	reachedWhileItLeaves("not sent");
	reachedWhileItLeaves("old answer");
	/* only a part of an answer left over: no whole line from the window yet */
	reachedWhileItLeaves("old answer", "part:{\"id\":777,\"content\":[");
#endif
	answerReadWithAnOldLine(false);
	answerReadWithAnOldLine(true);
	std::printf("test_mcp: ok\n");
	return 0;
}
