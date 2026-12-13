#pragma once
/* A list a window shows as rows: it is asked only for the cells on screen, so
 * a list of a million frames costs what forty rows cost. */

#include <cstdint>
#include <string>
#include <utility>

#include "chimera/vm/observable.hpp"
#include "chimera/vm/value.hpp"

namespace chimera::vm {

class RowModel
{
public:
	virtual ~RowModel() = default;

	virtual int64_t rowCount() const = 0;
	virtual int32_t columnCount() const = 0;
	virtual std::string columnName(int32_t column) const = 0;
	/* a name for a narrow column; the full name unless the list has a shorter one */
	virtual std::string columnShortName(int32_t column) const { return columnName(column); }
	virtual Value cell(int64_t row, int32_t column) const = 0;
	/* what a row is, beyond its cells, as flags the list defines (the piano
	 * roll: a lag frame, a frame in the greenzone) */
	virtual uint32_t rowFlags(int64_t) const { return 0; }
	/* a column whose cells are numbers to show as numbers (an analog
	 * control's), not marks */
	virtual bool columnIsNumber(int32_t) const { return false; }
	/* the least and the most such a column's number can be (an analog
	 * control's range), for a view to make it wide enough; both 0 when the
	 * list does not say */
	virtual std::pair<int64_t, int64_t> columnRange(int32_t) const { return {0, 0}; }
	/* a column not shown (the piano roll's hidden ones): drawn nowhere */
	virtual bool columnHidden(int32_t) const { return false; }
	/* the same in one of several views of these rows (TAStudio's input
	 * rolls, each with columns of its own) */
	virtual bool columnHiddenIn(int64_t view, int32_t column) const
	{
		(void)view;
		return columnHidden(column);
	}
	/* a column marked out (the piano roll's Auto-hold ones) */
	virtual bool columnEmphasized(int32_t) const { return false; }
	/* whose a column is: its player's number, 0 the console's (the piano
	 * roll's: as the core declares, ce_session_player_of) */
	virtual int32_t columnPlayer(int32_t) const { return 0; }
	/* the row shown after this one (the piano roll hides some lag frames);
	 * from -1, the first */
	virtual int64_t nextShown(int64_t row) const { return row + 1; }
	/* a note a row carries (the piano roll: a marker's text), "" for none */
	virtual std::string rowNote(int64_t) const { return {}; }

	/* anything may have changed, the number of rows and columns too */
	Signal<> reset;
	/* rows first..last (inclusive) changed in place */
	Signal<int64_t, int64_t> changed;
	/* rows were added at the end; the new count is rowCount() */
	Signal<int64_t, int64_t> appended;
	/* rows first..last (inclusive, as they were numbered) were taken out, the
	 * rows after them moved up; the new count is rowCount(). A view keeps
	 * what it built for every other row, where a reset builds every row anew
	 * (Lua's forms: closing one of 80 rebuilt the other 79 windows) */
	Signal<int64_t, int64_t> removed;

	/* the rows read again, the columns as they were: changed in place while
	 * there are as many rows as before, else the whole list again. A reset
	 * makes a view build every row it shows anew, which a list told so on
	 * every frame turned into most of the window's time (issue 404) */
	void refreshed(int64_t rowsBefore)
	{
		const int64_t now = rowCount();
		if (now != rowsBefore) reset.emit();
		else if (now > 0) changed.emit(0, now - 1);
	}
};

} // namespace chimera::vm
