/* mcp_local.hpp - internal: the MCP server with no window (docs/mcp-server.md).
 * Not part of the ABI.
 *
 * In a running Chimera the server's tools work on the project a person has
 * open, and TAStudio holds the movie. Here there is no window and no person:
 * chimera-mcp opens a machine of its own for the agent, and this class holds
 * the movie - its input, its undo history, its branches and markers - with
 * nothing but the engine under it.
 *
 * What the tools MEAN is not decided here. The engine's tools (memory, the
 * picture, RAM search, watches) are the same ones, and an edit arrives as the
 * step the engine made of it (mcp.cpp, "the editing tools"). What is this
 * class's own is what a window would do: open and save projects, keep the
 * undo history, move the playback position.
 *
 * It reads and writes only where it was told it may when it was started.
 */
#pragma once

#include "mcp.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ce_movie_log;
struct ce_project;

namespace chimera
{

struct McpLocalOptions
{
	std::string coresDir;               /* core packages are read from here and nowhere else */
	std::vector<std::string> fileDirs;  /* games, projects, movies and firmware may be read from these */
	std::string workDir;                /* everything written goes here; it may be read from too */
	bool gpu = false;                   /* ask for the GPU bridge, as chimera-run --gpu does */
	int64_t historyMiB = 256;           /* the budget of the saved states that make going back cheap */
	/* Issue 897: optional bounds and visibility for headless chimera-mcp (all 0 = off by default). */
	int64_t requestTimeoutMs = 0;       /* --timeout / CHIMERA_MCP_REQUEST_TIMEOUT */
	int64_t stallTimeoutMs = 0;         /* --stall-timeout / CHIMERA_MCP_STALL_TIMEOUT */
	int64_t heartbeatMs = 0;            /* --heartbeat / CHIMERA_MCP_HEARTBEAT */
	int64_t forceStopGraceMs = 1500;    /* grace between cooperative stop, guest stop, and wedged */
};

enum class McpStopReason : int
{
	None = 0,
	Cancelled = 1,
	Timeout = 2,
	Stall = 3,
};

/* Live progress and cooperative stop handle shared between the machine thread
 * running a tool call and the watchdog / status / progress threads (issue 897). */
struct McpLocalControl
{
	std::atomic<bool> stopRequested{ false };
	std::atomic<int> stopReason{ 0 };
	std::atomic<bool> guestStopped{ false };
	std::atomic<int64_t> frame{ -1 };
	std::atomic<int64_t> targetFrame{ -1 };
	std::atomic<uint64_t> steps{ 0 };
	std::mutex stageLock;
	std::string stage;

	bool stopped() const { return stopRequested.load(std::memory_order_relaxed); }

	void setStage(const std::string &name, int64_t curFrame = -1, int64_t target = -1)
	{
		{
			std::lock_guard<std::mutex> hold(stageLock);
			stage = name;
		}
		if (curFrame >= 0) frame.store(curFrame, std::memory_order_relaxed);
		targetFrame.store(target, std::memory_order_relaxed);
	}

	void noteFrame(int64_t curFrame, int64_t target = -1)
	{
		if (curFrame >= 0) frame.store(curFrame, std::memory_order_relaxed);
		if (target >= 0) targetFrame.store(target, std::memory_order_relaxed);
		steps.fetch_add(1, std::memory_order_relaxed);
	}

	std::string stageCopy()
	{
		std::lock_guard<std::mutex> hold(stageLock);
		return stage;
	}
};

class McpLocal
{
public:
	explicit McpLocal(const McpLocalOptions &options);
	~McpLocal();
	McpLocal(const McpLocal &) = delete;
	McpLocal &operator=(const McpLocal &) = delete;

	/* Runs one tool call and answers it. `control`, when given, receives live
	 * stage/frame updates and signals cooperative stops between frames. */
	McpResult call(const std::string &tool, const std::string &argumentsJson, McpLocalControl *control = nullptr);

	/* Thread-safe helpers called by the watchdog / cancel coordinator while
	 * `call` runs on the machine thread. */
	void requestSeekStop();
	bool requestGuestStop(const char *reason);
	void sampleSession(int64_t &liveFrame, uint64_t &frameSteps) const;

private:
	McpLocalOptions options;
	ce_project *project = nullptr;
	mutable std::mutex sessionLock;
	ce_session *session = nullptr;
	McpLocalControl *activeControl = nullptr;
	/* snapshot's states, by id, with the frame each was taken on (issue 571) */
	struct Kept { std::vector<uint8_t> bytes; int64_t frame = 0; };
	std::map<std::string, Kept> snapshots;
	int64_t snapshotCount = 0;
	ce_movie_log *movie = nullptr;      /* the movie being worked on; the session plays a copy of it */
	std::string projectPath;            /* where the project was opened from or last saved to, "" for neither */
	std::string firmwarePins;           /* [{"id", "sha1"}] of what the last start was given */
	std::vector<std::string> firmwareWarnings; /* its firmware against the project's pins */
	std::string packagePath;
	/* the package the machine started on (SHA-1 and version), read when it
	 * started, so a file put in its place later does not change what a save names */
	std::string runSha1;
	std::string runVersion;
	bool unsaved = false;
	int currentBranch = -1;
	std::vector<std::string> undoSteps; /* the movie's text before each edit, newest last */

	McpResult runHost(const std::string &tool, const std::string &argumentsJson);
	McpResult listCores();
	McpResult describeCore(const std::string &argumentsJson);
	McpResult openGame(const std::string &argumentsJson);
	McpResult openProject(const std::string &argumentsJson);
	McpResult saveProject(const std::string &argumentsJson);
	McpResult serverInfo() const;
	McpResult pause() const;
	McpResult exportMovie(const std::string &argumentsJson);
	McpResult closeMachine();

	bool startMachine(const std::string &firmwareJson, bool otherBuildAllowed, std::string &why);
	void dropMachine();
	void setSession(ce_session *next);
	bool stopped() const { return activeControl != nullptr && activeControl->stopped(); }
	void setStage(const char *name, int64_t curFrame = -1, int64_t target = -1);

	/* What was open, set aside while another opens: one machine at a time is
	 * all a process can hold, so the old one's session goes and its project and
	 * input are kept. An open that fails brings them back (engine analysis,
	 * 2026-10-18: a failed open used to lose the unsaved input). */
	struct Previous
	{
		ce_project *project = nullptr;
		ce_movie_log *movie = nullptr;
		std::string projectPath, packagePath, firmware;
		bool otherBuild = false, unsaved = false;
		int currentBranch = -1;
		std::vector<std::string> undoSteps;
	};
	Previous setAside();
	void giveUp(Previous &previous);
	std::string bringBack(Previous &previous);
	std::string startedFirmware;        /* what the running machine was started with */
	bool startedOtherBuild = false;
	std::string movieText() const;
	void rememberForUndo();
	bool movieChanged(int64_t fromFrame, std::string &why);
	bool landOn(int64_t frame, std::string &why);
	std::string hostStatus() const;

	bool mayRead(const std::string &path, std::string &resolved, std::string &why) const;
	bool mayWrite(const std::string &path, std::string &resolved, std::string &why) const;
	bool findPackage(const std::string &asked, std::string &path, std::string &why) const;
};

/* Coordinator for headless chimera-mcp (issue 897): owns the single machine
 * thread, enforces optional per-call/default request timeouts and the
 * frame-stall watchdog, honours mid-call notifications/cancelled, answers
 * `status` immediately while busy, formats live progress messages, and detaches
 * cleanly if a core wedges inside a single frame. */
using McpLocalCustomRunner = std::function<McpResult(const std::string &tool, const std::string &argumentsJson, McpLocalControl &control)>;
class McpLocalHost
{
public:
	explicit McpLocalHost(const McpLocalOptions &options,
		McpLocalCustomRunner customRunner = nullptr,
		std::function<void(const std::string &)> logSink = nullptr);
	~McpLocalHost();
	McpLocalHost(const McpLocalHost &) = delete;
	McpLocalHost &operator=(const McpLocalHost &) = delete;

	McpResult call(const std::string &tool, const std::string &argumentsJson, const std::atomic<bool> &cancelled);
	std::string progressMessage(const std::string &tool, long long seconds) const;
	bool isWedged() const;

private:
	struct State;
	std::shared_ptr<State> state;
	std::thread machineThread;
	std::thread watchdogThread;
};

} // namespace chimera
