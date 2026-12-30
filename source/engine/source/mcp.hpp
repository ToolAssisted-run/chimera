/* mcp.hpp - internal: the MCP server's shared parts (docs/mcp-server.md). Not
 * part of the ABI; the frontend's calls are the ce_mcp_* ones in engine.h.
 *
 * MCP (Model Context Protocol) is how an AI agent's program uses another
 * program: the other program lists tools, and the agent calls them. Three
 * pieces are here:
 *
 *   - the list of tools, the same for every program that offers them;
 *   - the protocol: one line of JSON in from the agent's program, one line
 *     out. chimera-mcp, the program the agent starts, runs this;
 *   - the link from chimera-mcp to a running Chimera, over the local pipe.
 *
 * The other end of that link - the part that lives in the running Chimera and
 * runs the tools on its machine - is behind ce_mcp_start and its neighbours.
 */
#pragma once

#include "local_pipe.hpp"
#include "movie_entry.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct cJSON;
struct ce_session;
struct ce_movie_log;

namespace chimera
{

/* The line a session's movie holds for these buttons (one byte each, in the
 * session's order; null for none pressed) and axis values (null for each at
 * rest). Defined in session.cpp. */
std::string sessionMovieEntry(const ce_session *s, const uint8_t *states, const int32_t *axes);
/* The text with every byte that does not begin or continue valid UTF-8
 * replaced by U+FFFD; what every reply goes through. */
std::string mcpValidUtf8(const std::string &in);
/* The columns a movie log's lines are in, for this session's machine: its
 * LogKey's when that names any, else the machine's own order. Defined in
 * session.cpp, with the three below. */
EntryLayout sessionLayoutOf(const ce_session *s, const ce_movie_log *log);
/* The lowest and highest value an axis takes, as its package declares them
 * (issue 731); both 0 when it declares none. False for no such axis. */
bool sessionAxisRange(const ce_session *s, int64_t index, int32_t &min, int32_t &max);
/* The LogKey that names a layout's columns with this machine's names. */
std::string sessionKeyOf(const ce_session *s, const EntryLayout &layout);
/* A line in that layout for these controls, and back (false when it cannot
 * be read). */
std::string sessionEntryIn(const ce_session *s, const EntryLayout &layout, const uint8_t *states, const int32_t *axes);
bool sessionDecodeIn(const ce_session *s, const EntryLayout &layout, const char *line, uint8_t *states, int32_t *axes);
/* `layout`, whose log has `key`, widened by every control `states` presses or
 * `axes` moves off its neutral that it does not have: a group of their own at
 * the end of the key. False when it lacks none. `newKey` is the log's key
 * then, and `columns` the new group's empty columns, which follow every line
 * (user-decided, 2026-10-18: a control the key lacks joins it). */
bool sessionWidenLayout(const ce_session *s, const EntryLayout &layout, const char *key,
	const uint8_t *states, const int32_t *axes, EntryLayout &wider, std::string &newKey, std::string &columns);
/* Gives a log that key, and every line of it those columns. */
void widenMovieLog(ce_movie_log *log, const std::string &newKey, const std::string &columns);
/* Sets a log's entries from `index` on (at most its length), adding those past
 * its end, with the journal's records for all of them in one write. Defined in
 * movie_log.cpp. */
void movieLogSetRange(ce_movie_log *log, int64_t index, const std::vector<std::string> &entries);

/* Thread-safe frame progress and emergency guest stop for headless chimera-mcp
 * (issue 897). Defined in session.cpp. */
int64_t sessionLiveFrame(const ce_session *s);
uint64_t sessionFrameSteps(const ce_session *s);
bool sessionStopGuestNow(ce_session *s, const char *reason);

struct McpTool
{
	const char *name;
	const char *description;
	const char *schema;  /* the JSON Schema of its arguments */
	bool changes;        /* it changes the movie or the machine: refused unless the person allowed changes */
	bool host;           /* the frontend runs it, not the engine */
	bool local;          /* it exists only where there is no window (mcp_local.hpp) */
	bool window = false; /* it exists only where there is a window */
};

/* A whole number given as text: decimal, or hex with 0x ("0x2E329"); and a
 * number written as such hex, as answers give addresses beside the number
 * (issue 571). */
bool mcpParseInteger(const std::string &text, uint64_t &value);
std::string mcpHex(uint64_t value);

/* freeze and unfreeze, read (issue 571): a memory freeze (domain, address,
 * size, value, its condition as ce_session_freeze takes one), a property's
 * (property, text), or what unfreeze lets go of (index, all, a place). False
 * with why for arguments that do not make one. */
struct McpFreezeAsk
{
	std::string domain, property, text;
	int64_t address = 0, index = -1;
	int32_t size = 1, compareKind = 0;
	uint64_t value = 0, compare = 0;
	bool bigEndian = false, all = false;
};
bool mcpReadFreeze(const std::string &tool, const std::string &argumentsJson, McpFreezeAsk &ask, std::string &why);

/* Whether a tool is offered by this program: a tool of one kind of server is
 * not listed, or run, by the other. */
bool mcpOffered(const McpTool &tool);

/* Whether this program serves a machine of its own, with no window. It
 * decides which tools are listed and what the introduction says. */
void mcpSetLocal(bool local);

const McpTool *mcpTools(size_t &count);
const McpTool *mcpFindTool(const std::string &name);
/* The area of Chimera a tool belongs to, as ce_mcp_tools names it; "other"
 * for one that is in no area yet (issue 732) */
const char *mcpToolGroup(const std::string &name);

/* What a tool call ends with: the MCP "content" array as JSON text, and
 * whether it is an error. */
struct McpResult
{
	std::string content;
	bool isError = false;
};

/* freeze and unfreeze, on the engine's list (a window reads it back into its
 * Cheats list, ce_session_freeze_changes): answers the list as list_freezes does */
McpResult mcpFreezeTool(ce_session *s, const std::string &tool, const std::string &argumentsJson);
/* one search_filter on the agent's search, for search_steps between its seeks */
McpResult mcpSearchFilter(ce_session *s, const std::string &argumentsJson);
/* diff_memory (issue 571): phase 0 keeps the range as it is on frame_a, phase
 * 1 compares it with frame_b's; the frontend or the windowless server moves
 * the machine between them */
McpResult mcpDiffMemoryNow(ce_session *s, int phase, const std::string &argumentsJson);

/* [{"type":"text","text":<text>}] */
std::string mcpTextContent(const std::string &text);
McpResult mcpError(const std::string &sentence);

/* capture_series (issue 355), the same for the window's server and the
 * windowless one. The engine reads the agent's arguments into a plan - the
 * frames to take pictures of, how to scale them, where to write them - and
 * hands it, as the call's prepared arguments, to whoever moves the machine;
 * it takes each picture when the machine is on one of those frames. */
struct McpShotPlan
{
	std::vector<int64_t> frames;
	int64_t maxWidth = 320;
	std::string folder;              /* "" for no files */
	std::string name = "shot-{n}.png";
	bool images = true;              /* the pictures are in the answer */
	double framesPerSecond = 0;      /* the machine's own, for the seconds a shot is at */
};
bool mcpReadShotPlan(const std::string &preparedJson, McpShotPlan &plan);
/* A picture of the frame the machine is on - `frame`, as whoever moved it
 * counts - as shot n (from 1) of the plan: its facts as a JSON object, and
 * the PNG (base64) for the answer when the plan wants them. The file, when
 * the plan has a folder, is written. */
bool mcpTakeShot(ce_session *s, const McpShotPlan &plan, size_t n, int64_t frame, std::string &factsJson, std::string &pictureBase64, std::string &why);
/* The answer to capture_series: the frontend's text, which is a JSON
 * object, with "shots" added, then the pictures. */
std::string mcpShotsContent(const std::string &answerJson, const std::vector<std::string> &facts, const std::vector<std::string> &pictures);

/* list_cores and describe_core over these folders, and a core of them by its
 * file or its name: the windowless server's cores folder, or the window's
 * (mcp_local.cpp). */
McpResult mcpListCores(const std::vector<std::string> &dirs);
McpResult mcpDescribeCore(const std::vector<std::string> &dirs, const std::string &argumentsJson);
bool mcpFindPackage(const std::vector<std::string> &dirs, const std::string &asked, std::string &path, std::string &why);

/* Runs one tool call for the protocol. */
using McpExecutor = std::function<McpResult(const std::string &tool, const std::string &argumentsJson)>;

/* One line from the agent's program in, the line to send back out - empty
 * when the line needs no answer. `client`, when given, receives the name and
 * version the agent's program gave when it introduced itself. */
std::string mcpHandleLine(const std::string &line, const McpExecutor &execute, std::string *client);

/* chimera-mcp's loop over what the agent's program sends (issue 693). It used
 * to answer one line at a time, a tool call only when it had finished: a call
 * that ran longer than the agent's program waits (60 s for many) held every
 * line after it, a ping or a status call too, and the agent's program cancelling
 * the call changed nothing. Here:
 *
 *   - a line that is not a tool call is answered at once;
 *   - each tool call runs on a thread of its own, so a slow one holds up no
 *     other line, and its answer - an error too - is sent when it ends;
 *   - notifications/cancelled sets the call's flag, which the runner watches,
 *     and that call is not answered, as the protocol asks;
 *   - a call that came with a progress token is said to be still running
 *     (notifications/progress) every `progressMs` while it runs.
 *
 * `write` sends one line to the agent's program; it is called from several
 * threads, one at a time. `client` is as for mcpHandleLine, and is written only
 * on the thread that calls line(). */
using McpRunner = std::function<McpResult(const std::string &tool, const std::string &argumentsJson, const std::atomic<bool> &cancelled)>;
class McpServer
{
public:
	McpServer(McpRunner run, std::function<void(const std::string &)> write, std::string *client);
	/* waits up to kGraceMs for the calls still running to end, then cancels
	 * those that have not, as the agent's program that gave the lines has
	 * gone, and waits for them to end (issue 808) */
	~McpServer();
	static constexpr int kGraceMs = 10000;
	/* the time the calls still running are given, for tests */
	void setGraceOnEnd(int ms);
	McpServer(const McpServer &) = delete;
	McpServer &operator=(const McpServer &) = delete;

	/* one line from the agent's program */
	void line(const std::string &line);
	/* how often a call with a progress token is said to be running, in ms */
	void setProgressEvery(int ms);
	/* optional formatter for notifications/progress messages (issue 897);
	 * returning "" falls back to the default message */
	void setProgressMessage(std::function<std::string(const std::string &tool, long long seconds)> provider);
	/* how many calls may run at once; one more is answered with an error */
	static constexpr int kMostAtOnce = 16;
	/* a line of the server's own to the agent's program, a notification,
	 * written between the others (issue 732) */
	void send(const std::string &line);

private:
	struct Impl;
	Impl *impl;
};
/* chimera-mcp's link to the window, for mcpHandleLine (issue 571): `tools`
 * gives the window's tools as a JSON array while one is connected ("" when
 * not), listed in place of this program's; `greet` reaches the window at
 * initialize and gives the warning for a window of another build ("" for
 * none), added to the instructions. */
void mcpSetWindowListing(std::function<std::string()> tools, std::function<std::string()> greet);
/* a tool as tools/list gives it */
::cJSON *mcpToolDefinition(const McpTool &tool);

/* Runs one tool call at once, on the calling thread, where there is no
 * frontend to hand anything to: the engine's own tools on `s` and `log`, and
 * for a tool the movie's holder runs, `host` - after the engine has checked
 * an edit and worked out the step it amounts to, and with the watched values
 * added to an answer that lands on a frame. Nothing is refused for not being
 * allowed: where there is no window, the machine is the agent's own. */
using McpHostRunner = std::function<McpResult(const std::string &tool, const std::string &argumentsJson)>;
using McpProgressSink = std::function<void(const char *stage, int64_t frame, int64_t targetFrame)>;
McpResult mcpRunDirect(const std::string &tool, const std::string &argumentsJson, ce_session *s, const ce_movie_log *log,
	const std::string &hostStatusJson, const McpHostRunner &host,
	const std::atomic<bool> *stop = nullptr, const McpProgressSink &onProgress = {});

/* A greeting's id: 128 bits from the system's random source as 32 hex
 * digits, another for every greeting, whichever program or run makes it. And
 * whether a text is one a window gives back: 1 to 64 letters, digits and
 * '-'. */
std::string mcpGreetingId();
bool mcpGreetingIdGood(const std::string &id);

/* A greeting that has been sent, and which line answers it: the first greeting
 * answer with its id. One with another id, or with "", is another client's.
 * One with no id at all is from a window that knows none, so it is taken,
 * as it always was, unless this window has shown that it does know them. */
struct McpGreeting
{
	std::string id;
	bool knowsIds = false;
	/* `answer` is given the greeting answer on the line, if there is one */
	bool answeredBy(const std::string &line, std::string &answer);
};

/* The link from chimera-mcp to a running Chimera. It connects when a call
 * needs it and again after Chimera, or its server, went away and came back,
 * so the agent's program never has to be restarted for that.
 *
 * Several threads may call at once (issue 693: McpServer runs each call on a
 * thread of its own). Their requests share the one pipe, and each answer goes
 * to the call it is for, by its number. The pipe is opened, read and closed
 * by one thread of the link's own, made when it is first needed, which lasts
 * as long as the link (local_pipe.hpp says why); the calls only send. */
class McpLink
{
public:
	McpLink() = default;
	~McpLink(); /* no call may be under way */
	McpLink(const McpLink &) = delete;
	McpLink &operator=(const McpLink &) = delete;

	/* The name the running Chimera shows in Tools > MCP Server... */
	void setClient(const std::string &nameAndVersion);
	/* this program's own path, which the window shows (issue 571) */
	void setProgramPath(const std::string &path);
	/* `cancelled`, when given and set while the call waits, ends the wait at
	 * once and tells Chimera, which then does not run the call, or stops it
	 * where it is when it moves the machine (issue 693) */
	McpResult call(const std::string &tool, const std::string &argumentsJson, const std::atomic<bool> *cancelled = nullptr);
	/* reaches the window now when it is not reached yet, and says what call's
	 * answers would: the warning for a window of another build, or "" */
	std::string greet();
	/* the window's tools as tools/list gives them, "" until a window that
	 * sends them was reached (issue 571) */
	std::string windowTools();
	/* the window's tools differ from what was listed before: once */
	bool takeToolsChanged();
	/* run on the link's own thread, without its lock, when the window sends
	 * its tools again while it is reached: a person turned some on or off in
	 * it (issue 732). nullptr for nothing; set to nullptr, no run of the one
	 * before is under way any more. */
	void onToolsChanged(std::function<void()> run);

	/* how long a call may wait for Chimera to take it up, and (in Chimera) how
	 * old a waiting call may be and still be run. The second is the shorter,
	 * so a call the agent was told had failed is never run afterwards. */
	static constexpr int kTakeUpMs = 30000;
	static constexpr int kStaleMs = 25000;

private:
	std::mutex lock;                    /* everything below */
	std::condition_variable changed;    /* an answer came, or anything below changed */
	/* opened, read and closed by ioThread alone; it reads without the lock,
	 * and does the rest, as the calls do their sending, with it */
	PipeClient pipe;
	std::thread ioThread;
	bool stopping = false;
	/* the window has been reached and greeted, and the pipe not dropped since */
	bool reached = false;
	/* a call asks for the window to be reached: what the last try ended with,
	 * and how many there have been */
	bool reachAsked = false;
	std::string reachError;
	uint64_t reachTries = 0;
	/* which connection this is: moved on when one is made and when it is
	 * dropped, so no two have a number in common, and a call sent on another
	 * has lost its answer. dropAsked: this one, which a send failed on, is to
	 * be dropped */
	uint64_t generation = 0;
	bool dropAsked = false;
	struct Waiting
	{
		bool started = false, done = false;
		McpResult result;
	};
	std::map<uint64_t, Waiting *> waiting;
	std::string client;
	uint64_t nextId = 1;
	/* what the running Chimera said of itself when it answered the greeting:
	 * a warning added to every answer when its build is not this program's */
	std::string mismatch;
	std::string windowDefinitions, programPath;
	bool toolsChanged = false;
	/* onToolsChanged's, under a lock of its own, which is held while it runs */
	std::mutex toolsNotifyLock;
	std::function<void()> toolsNotify;
	/* with the lock held: the window's tools as it lists them now, and
	 * toolsChanged set when they are not what was listed before them */
	void takeDefinitions(const ::cJSON *definitions);
	void io();
	/* ioThread's, with the lock held */
	bool greetWindow(std::string &error);
	/* with the lock held, which is let go while a send ends */
	void dropPipe(std::unique_lock<std::mutex> &hold);
	/* with the lock held, which is let go meanwhile: the window reached, or
	 * false with why; and the connection `on` gone, if it is not already */
	bool reach(std::unique_lock<std::mutex> &hold, std::string &error);
	void leave(std::unique_lock<std::mutex> &hold, uint64_t on);
	/* with the lock held, which is let go while the line is sent: the
	 * reading thread reads on meanwhile (2026-12-05) */
	bool sendLine(std::unique_lock<std::mutex> &hold, const std::string &line);
	/* one line at a time, so that two calls' lines are never mixed; and how
	 * many sends are under way, which the pipe is not closed under */
	std::mutex sendLock;
	int sending = 0;
	/* with the lock held: a line from the pipe, given to the call it answers */
	void takeAnswer(const std::string &line);
};

/* For tests only (issue 693): what McpLink asks before it sends a line (true:
 * the send is to fail), and what it runs after a request's send failed,
 * without its lock and before it looks at the connection again. */
void mcpSendFaultForTests(std::function<bool(const std::string &line)> fails, std::function<void()> afterFailed);
/* For tests only (2026-12-05): what McpLink runs once a line has been sent,
 * on the thread that sent it and without its lock. */
void mcpAfterSendForTests(std::function<void(const std::string &line)> sent);

/* For tests only (issue 693): in the running Chimera, a call that waits while
 * another has run for `longMs` is answered "busy" once it has waited `waitMs`,
 * rather than at kStaleMs. 10000 and 1000 unless set. */
void mcpBusyLimitsForTests(int longMs, int waitMs);

/* What chimera-mcp and the running Chimera say of each other (issue 571): a
 * sentence for the agent when their builds differ, naming the tools one has
 * and the other does not and the chimera-mcp to point at; "" when they match.
 * otherTools is nullptr when the other side did not list its tools (a build
 * from before 2026-11-12); program is the window's own chimera-mcp, or "". */
std::string mcpBuildMismatch(bool fromWindow, const std::string &otherBuild, const std::vector<std::string> *otherTools,
	const std::string &program);

} // namespace chimera
