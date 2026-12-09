#pragma once
/* Branches: other versions of the movie, kept to come back to. Making one
 * keeps the inputs and markers as they are, and the frame the machine is
 * on; loading one puts them back and the machine on that frame. The states
 * before the first frame where the two movies differ still hold, so only
 * what follows it is run again. */

#include <functional>
#include <set>

#include "chimera/vm/piano_roll_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "chimera/vm/view_model.hpp"

namespace chimera::vm {

class BranchesViewModel : public ViewModel
{
public:
	BranchesViewModel(Dispatcher &dispatcher, InputLog &inputs, SessionViewModel &session, PianoRollViewModel &roll);

	Property<int64_t> count{0};
	Property<std::string> status;
	/* branches the machine has made (their states kept or not), branches
	 * loaded, and whether the last one loaded came from its state */
	Property<int64_t> made{0};
	Property<int64_t> loads{0};
	Property<bool> loadedFromState{false};
	/* the branch picked in the list (-1: none), and what Undo would take
	 * back, as Chimera names it ("Undo Branch Load"...; "" for nothing) */
	Property<int64_t> selected{-1};
	Property<std::string> undoText;
	/* the text the next branch made is given when none is (Lua's tastudio.setbranchtext) */
	Property<std::string> newBranchText;
	/* the number in the name the next branch is given when it has none
	 * ("Branch 7"): one more than the highest any branch of the project has
	 * had, so never one a branch had before, a removed one's included
	 * (user-decided, 2026-12-07, issue 733) */
	Property<int64_t> nextNumber{1};
	/* TAStudio's branch settings: a double click on a branch loads it; and
	 * the old way, where loading a branch only puts the machine on its
	 * frame (Chimera's "old control scheme for branches", as it is when
	 * not recording) */
	Property<bool> loadOnDoubleClick{true};
	Property<bool> oldControlScheme{false};
	/* TAStudio's "Keep playing after loading a branch": a person's load (the
	 * Load button, the menu, a double click, a hotkey, Undo Branch Load) of
	 * a branch while the game plays leaves it playing from the branch's
	 * frame; one made while paused stays paused. Off, every load pauses, as
	 * before. A script's load (Lua, MCP) pauses either way
	 * (user-decided, 2026-12-09, issue 786). */
	Property<bool> keepPlayingAfterLoad{false};
	/* a branch's picture, shown while the pointer is over it, as Chimera
	 * shows it: no side longer than previewSide (TAStudio's "branch
	 * screenshot size", 64 to 4096, 320 at first); a smaller one as it is.
	 * previewing is the branch shown (-1 none), previewWidth and
	 * previewHeight the size to show it at */
	Property<int64_t> previewSide{320};
	Property<int64_t> previewing{-1};
	Property<int64_t> previewWidth{0}, previewHeight{0};
	Picture preview;
	Signal<> previewChanged;
	/* TAStudio's "branch screenshots show what is drawn over the picture":
	 * a branch made or updated keeps the picture as the window shows it,
	 * with the counters, messages, RAM Watch's values, the input display and
	 * what scripts draw over it, for its preview; off, the machine's picture
	 * alone, as before (user-decided, 2026-12-09, issue 766). Only branches
	 * made or updated after it is turned on have one. */
	Property<bool> previewWithOsd{false};
	/* the window's: the picture area as it is drawn, no side longer than
	 * `side`, handed to `done` on the view's thread when it is ready, or
	 * never when it cannot be had. Unset (no window), a branch keeps the
	 * machine's picture alone. */
	std::function<void(int64_t side, std::function<void(Picture::Frame)> done)> grabShown;
	/* the current branch: the one last loaded, made or updated (-1 none) */
	Property<int64_t> current{-1};
	/* whether the movie holds what the branch does not: an input, or a
	 * marker of the person's (where the machine is does not count, nor the
	 * run's own markers, which follow the input) */
	bool differsFrom(size_t branch) const;
	/* a branch loaded, made or updated, removed: its place in the list (Lua's tastudio callbacks) */
	Signal<int64_t> branchLoaded, branchSaved, branchRemoved;

private:
	/* what the message after a person's load adds: that the branch left did
	 * not hold the changes made since (loadWithWarning) */
	std::string loadWarning_;
	Connection previewSideWatch_;
	class Rows : public RowModel
	{
	public:
		explicit Rows(BranchesViewModel &vm) : vm_(vm) {}
		int64_t rowCount() const override { return static_cast<int64_t>(vm_.branches_.size()); }
		int32_t columnCount() const override { return 5; }
		std::string columnName(int32_t column) const override;
		Value cell(int64_t row, int32_t column) const override;

	private:
		BranchesViewModel &vm_;
	};

	bool index(const Args &a, size_t &out, std::string &error) const;
	/* the run as it stands, as a new branch (slot -1, or past the last) or
	 * over the one at `slot`; where it went */
	int64_t keepRun(int64_t slot, std::string name);
	void changed();
	/* Chimera's one step of branch undo: what it puts back, and of what kind;
	 * a branch kept for it that is in no list loses its state file when it
	 * is no longer needed */
	enum class Undo { None, Load, Update, Text, Remove };
	Undo undo_ = Undo::None;
	SessionViewModel::Branch backup_;
	int64_t backupAt_ = -1;
	/* the branches a removal took, each with the place it had, in the
	 * list's order: Undo puts them all back (issue 494) */
	std::vector<std::pair<int64_t, SessionViewModel::Branch>> removed_;
	void keepBackup(Undo kind, SessionViewModel::Branch b, int64_t at);
	void keepLoadBackup();
	/* the window's picture with what is over it, for the branch `id`, when
	 * previewWithOsd is on (issue 766) */
	void takeShot(uint64_t id);
	/* the branch at `i` loaded; `person`: a person's load (loadWithWarning),
	 * whose long replay can be cancelled, putting the run back as it was
	 * (issue 595) */
	void loadAt(size_t i, bool person);
	void dropBackup();
	bool listed(uint64_t id) const;
	/* the branches at these places taken out of the list, kept for Undo */
	void remove(std::vector<size_t> places);

	InputLog &inputs_;
	SessionViewModel &session_;
	PianoRollViewModel &roll_;
	std::vector<SessionViewModel::Branch> branches_;
	Rows rows_{*this};
	/* the highest number a branch of the project has taken (issue 733): kept
	 * in the project's TAStudio part as LastBranchNumber, and read from it
	 * as the project opens (savedNumber_, until its branches come) */
	int64_t lastNumber_ = 0, savedNumber_ = 0;
	/* the highest number in the branches' names that are as the default
	 * name is written ("Branch 12"), 0 for none */
	int64_t highestNamed() const;
	void renumber();
	Connection tastudioWatch_;
	Connection loadedWatch_;
	Connection closedWatch_;
	uint64_t lastId_ = 0;
	/* the branches the machine has not made yet: their frame is not shown
	 * until it says which frame it made them at, a frame or so after the
	 * one the window showed when asked (issue 679) */
	std::set<uint64_t> making_;
};

} // namespace chimera::vm
