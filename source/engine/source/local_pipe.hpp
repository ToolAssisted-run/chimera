/* local_pipe.hpp - internal: one line-based pipe between two programs of the
 * same user on the same machine. Not part of the ABI.
 *
 * It exists for the MCP server (docs/mcp-server.md): a running Chimera is one
 * end, and chimera-mcp, the program an agent starts, is the other. Lines of
 * text go both ways, each ended by '\n'.
 *
 * What it is on each system:
 *   - Windows: a named pipe, \\.\pipe\chimera-mcp-<user>, that only the user
 *     who made it may open and that refuses clients from other machines.
 *   - Linux: two FIFO files in a folder only the user can enter
 *     ($XDG_RUNTIME_DIR/chimera-mcp, else /tmp/chimera-mcp-<uid>).
 *
 * Neither is a socket and no network API is used: Chimera has no network code
 * (docs/core-manager.md, "Nothing reaches the network").
 *
 * One server at a time for a user, and one client at a time for a server. A
 * second of either is refused with a sentence that says so. A second Chimera
 * of the same user can serve under another name: set the environment variable
 * CHIMERA_MCP_NAME to the same word for it and for its chimera-mcp.
 *
 * Threads: an object of either class is used by one thread at a time, but
 * for send, which may run while another thread waits. Waiting (and a client's
 * connecting) is for one thread that lasts as long as the connection: on
 * Windows a wait leaves a read under way, which ends with the thread that
 * began it (issue 693).
 */
#pragma once

#include <functional>
#include <string>

namespace chimera
{

/* What a wait ended with. */
enum class PipeEvent
{
	Nothing,      /* the time ran out */
	Line,         /* a whole line was read (without its '\n') */
	Connected,    /* server: a client has opened the pipe */
	Disconnected, /* the other end went away */
};

/* The end a running Chimera holds. */
class PipeServer
{
public:
	PipeServer();
	~PipeServer();
	PipeServer(const PipeServer &) = delete;
	PipeServer &operator=(const PipeServer &) = delete;

	/* Makes the pipe. False with `error` when it cannot be made, which
	 * includes another program of this user already serving on it. */
	bool open(std::string &error);
	void close();

	/* Waits up to timeout_ms for something to happen. */
	PipeEvent wait(int timeout_ms, std::string &line);
	/* Sends one line (a '\n' is added). False when the client is gone, or
	 * does not read it within five seconds; part of it may have gone. */
	bool send(const std::string &line);
	/* Ends the connection with the client now, as when it leaves, and listens
	 * for the next. Its next wait says nothing of it (2026-12-05). */
	void dropClient();

	/* The pipe's name or folder, for a person to read. */
	std::string name() const;

private:
	struct Impl;
	Impl *impl;
};

/* The end chimera-mcp holds. */
class PipeClient
{
public:
	PipeClient();
	~PipeClient();
	PipeClient(const PipeClient &) = delete;
	PipeClient &operator=(const PipeClient &) = delete;

	/* Opens the pipe a server made. False with `error` when there is no
	 * server, or when another client has it. A server that is there but not
	 * listening, as one is for a moment after a client leaves, is asked
	 * again for up to kListenMs. */
	bool connect(std::string &error);
	static constexpr int kListenMs = 300;
	void close();
	bool connected() const;

	bool send(const std::string &line);
	/* Line, Nothing (time ran out) or Disconnected. */
	PipeEvent wait(int timeout_ms, std::string &line);
	/* The line wait gave last was for the client before this one. With FIFOs
	 * (not on Windows) a client can be given such lines, and the end that
	 * follows them, while the server has yet to see it come: they are not
	 * the server's end gone. Only whole lines that are not said to be
	 * another's tell that the server has written to this client. */
	void lineWasNotOurs();

private:
	struct Impl;
	Impl *impl;
};

/* The name of CHIMERA_MCP_NAME, given by the program instead of by the
 * environment; it wins over the variable. Empty for none. Set before any open. */
void pipeName(const std::string &name);

/* For tests only: a name added to the pipe's own, so that a test does not meet
 * the pipe of a Chimera the same user is running. Set before any open. */
void pipeNameSuffixForTests(const std::string &suffix);

/* For tests only: called as an end of the pipe passes a point where what the
 * other end does meanwhile matters, so that a test can hold it there. Not on
 * Windows, whose pipe has none of them. Set while no end is open. The points:
 *   "client-half-open"   it has opened its reading end, not its writing end
 *   "client-open"        it has opened both
 *   "client-refused"     nobody reads what it would write
 *   "client-mixed"       its ends are two servers', one started since the other
 *   "client-not-sent"    it could not send a line
 *   "client-read"        it has read something
 *   "client-finds-nothing" it has looked for something to read and there is
 *                        none. Nobody may be writing, which it is told on
 *                        Linux, and on a Mac only by a read (local_pipe.cpp)
 *   "server-sees-end"    the client has gone, and the server has yet to act
 *   "server-not-reading" it has closed its reading end, to open it again */
void pipePointForTests(std::function<void(const char *point)> reached);

} // namespace chimera
