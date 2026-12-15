/* TAStudio's piano roll (issue 621): with more columns than room it scrolls
 * along them, and a click still lands on the column shown there; a press on
 * a cell picks that frame, as a press on the frame number does, and so does
 * a press in the narrow column before the numbers, which also moves the
 * machine there (issue 828); a drag held past the bottom of the roll
 * scrolls its rows on and goes on setting cells;
 * the middle button is a signal of its own (TAStudio plays or pauses). The
 * clicks go through a real window, the way Qt delivers them.
 *
 * With the scroll bar along its foot, the rows end where the bar begins: the
 * row cut short at the bottom was drawn on under the bar, and the bar, drawn
 * see-through over it, hid it (issue 795). The frames counted in view are
 * those above the bar, and the last frame, scrolled to, is whole above it.
 *
 * While an analog cell is picked, Up and Down change its value and Page Down,
 * Home and End still move the picked frame (2026-12-15). */
#include <QGuiApplication>
#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>

#include <cstdio>

#include "../piano_roll_item.hpp"
#include "../qml_view_model.hpp"
#include "chimera/vm/rows.hpp"

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

/* a thousand frames of thirty buttons */
class Frames : public chimera::vm::RowModel
{
public:
	int64_t rowCount() const override { return 1000; }
	int32_t columnCount() const override { return 30; }
	std::string columnName(int32_t c) const override { return "B" + std::to_string(c); }
	chimera::vm::Value cell(int64_t, int32_t) const override { return {}; }
};

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQuickWindow window;
	window.resize(200, 400); /* taller than the roll: a drag can leave it and stay in the window */
	chimera::qt::PianoRollItem roll;
	roll.setParentItem(window.contentItem());
	roll.setWidth(200);
	roll.setHeight(160);
	Frames frames;
	chimera::qt::QmlRows rows(frames, nullptr);
	roll.setRows(&rows);

	int middles = 0;
	qint64 pressedRow = -1, firstPicked = -1, lastPicked = -1, draggedTo = -1;
	int pressedColumn = -1, draggedColumn = -1;
	QObject::connect(&roll, &chimera::qt::PianoRollItem::middlePressed, &roll, [&] { middles++; });
	QObject::connect(&roll, &chimera::qt::PianoRollItem::cellPressed, &roll, [&](qint64 row, int column, bool) {
		pressedRow = row;
		pressedColumn = column;
	});
	QObject::connect(&roll, &chimera::qt::PianoRollItem::cellDragged, &roll, [&](qint64 row, int column) {
		draggedTo = row;
		draggedColumn = column;
	});
	QObject::connect(&roll, &chimera::qt::PianoRollItem::selectionRequested, &roll, [&](qint64 first, qint64 last) {
		firstPicked = first;
		lastPicked = last;
		roll.setSelectFirst(first);
		roll.setSelectLast(last);
	});
	QObject::connect(&roll, &chimera::qt::PianoRollItem::topRowRequested, &roll, [&](qint64 row) { roll.setTopRow(row); });
	window.show();
	CHECK(QTest::qWaitForWindowExposed(&window));

	const int h = roll.rowHeight();
	/* the roll is as wide as its columns and the window is not */
	CHECK(roll.contentExtent() > 200);
	CHECK(roll.scrollX() == 0 && roll.scrollMax() == roll.contentExtent() - 200);

	/* a cell of the first column: the frame is picked, and the cell pressed */
	const int y2 = h + 2 * h + h / 2; /* the third frame */
	QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(150, y2));
	CHECK(pressedRow == 2);
	CHECK(firstPicked == 2 && lastPicked == 2);
	const int columnAt150 = pressedColumn;
	/* with Shift held, the frames from there to the one pressed */
	QTest::mouseClick(&window, Qt::LeftButton, Qt::ShiftModifier, QPoint(150, h + 5 * h + h / 2));
	CHECK(firstPicked == 2 && lastPicked == 5);

	/* the narrow column left of the frame numbers: a press there moves the
	 * machine to the frame and picks it too, as a press on a cell does, Shift
	 * extending from where picking began; while the press is held the machine
	 * follows the pointer and the frame picked stays (issue 828) */
	{
		qint64 clicked = -1;
		const QMetaObject::Connection seeks =
			QObject::connect(&roll, &chimera::qt::PianoRollItem::frameClicked, &roll, [&](qint64 row) { clicked = row; });
		const int narrow = 3, y4 = h + 4 * h + h / 2, y7 = h + 7 * h + h / 2;
		pressedRow = -1;
		QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(narrow, y4));
		std::printf("a click in the narrow column on frame 4: the machine sent to %lld, frames %lld to %lld picked\n",
			static_cast<long long>(clicked), static_cast<long long>(firstPicked), static_cast<long long>(lastPicked));
		CHECK(clicked == 4 && pressedRow == -1);
		CHECK(firstPicked == 4 && lastPicked == 4);
		if (const QString folder = qEnvironmentVariable("CHIMERA_TEST_PICTURES"); !folder.isEmpty())
			window.grabWindow().save(folder + QStringLiteral("/roll-narrow-column-click.png"));
		QTest::mouseClick(&window, Qt::LeftButton, Qt::ShiftModifier, QPoint(narrow, y7));
		std::printf("  then with Shift on frame 7: the machine sent to %lld, frames %lld to %lld picked\n", static_cast<long long>(clicked),
			static_cast<long long>(firstPicked), static_cast<long long>(lastPicked));
		CHECK(clicked == 7);
		CHECK(firstPicked == 4 && lastPicked == 7);
		/* a drag from frame 2 down to frame 6: the machine follows, the picking stays on frame 2 */
		QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, QPoint(narrow, y2));
		QTest::mouseMove(&window, QPoint(narrow, y2 + 2 * h));
		QTest::mouseMove(&window, QPoint(narrow, y2 + 4 * h));
		std::printf("  a drag from frame 2 to frame 6: the machine sent to %lld, frames %lld to %lld picked\n", static_cast<long long>(clicked),
			static_cast<long long>(firstPicked), static_cast<long long>(lastPicked));
		CHECK(clicked == 6);
		CHECK(firstPicked == 2 && lastPicked == 2);
		QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, QPoint(narrow, y2 + 4 * h));
		CHECK(firstPicked == 2 && lastPicked == 2 && pressedRow == -1);
		QObject::disconnect(seeks);
	}

	/* scrolled along, the same place is a column further on, and never past the end */
	roll.setScrollX(100);
	CHECK(roll.scrollX() == 100);
	QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(150, y2));
	CHECK(pressedColumn > columnAt150);
	roll.setScrollX(1000000);
	CHECK(roll.scrollX() == roll.scrollMax());
	QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(198, y2));
	CHECK(pressedColumn == 29);
	roll.setScrollX(0);

	/* the middle button: a signal, no cell pressed */
	pressedRow = -1;
	QTest::mouseClick(&window, Qt::MiddleButton, Qt::NoModifier, QPoint(150, y2));
	CHECK(middles == 1 && pressedRow == -1);

	/* a drag held past the bottom scrolls the rows on, and sets the cells it reaches */
	roll.setTopRow(0);
	const int shown = roll.visibleRows();
	CHECK(shown > 3 && shown < 20);
	QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, QPoint(150, y2));
	CHECK(pressedRow == 2);
	QTest::mouseMove(&window, QPoint(150, 159));
	QTest::mouseMove(&window, QPoint(150, 159 + 4 * h));
	CHECK(QTest::qWaitFor([&] { return roll.topRow() >= 20; }, 3000));
	CHECK(draggedTo >= shown + 10 && draggedColumn == pressedColumn);
	/* held still it goes on, and the pointer back inside stops it */
	const qint64 top = roll.topRow();
	CHECK(QTest::qWaitFor([&] { return roll.topRow() > top; }, 3000));
	QTest::mouseMove(&window, QPoint(150, y2));
	QTest::qWait(150);
	const qint64 stopped = roll.topRow();
	QTest::qWait(250);
	CHECK(roll.topRow() == stopped);
	QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, QPoint(150, y2));
	/* and let go, it stays still */
	QTest::mouseMove(&window, QPoint(150, 159 + 4 * h));
	QTest::qWait(250);
	CHECK(roll.topRow() == stopped);

	/* up the same way: a drag past the top, from a frame down the roll */
	roll.setTopRow(500);
	QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, QPoint(150, y2));
	QTest::mouseMove(&window, QPoint(150, 0));
	CHECK(QTest::qWaitFor([&] { return roll.topRow() < 480; }, 3000));
	QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, QPoint(150, 0));

	/* the roll moved by itself under a held press (it follows the current frame,
	 * and a seek back after an edit sends that far up the roll): the pointer is
	 * over other rows then, and the next move must not set every row between
	 * the row pressed and the one now under it (issue 659) */
	roll.setTopRow(500);
	draggedTo = -1;
	int dragged = 0;
	QMetaObject::Connection counter = QObject::connect(&roll, &chimera::qt::PianoRollItem::cellDragged, &roll, [&](qint64, int) { dragged++; });
	QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, QPoint(150, y2));
	CHECK(pressedRow == 502);
	roll.setTopRow(100);
	QTest::mouseMove(&window, QPoint(150, y2 + 1));
	QTest::mouseMove(&window, QPoint(150, y2 + h));
	CHECK(dragged == 0 && draggedTo == -1);
	QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, QPoint(150, y2 + h));
	/* a drag that is not scrolled by itself goes on setting the rows it passes, as before */
	roll.setTopRow(500);
	QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, QPoint(150, y2));
	QTest::mouseMove(&window, QPoint(150, y2 + 2 * h));
	CHECK(dragged == 2);
	QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, QPoint(150, y2 + 2 * h));
	QObject::disconnect(counter);

	/* the bar along the foot, as TAStudio.qml gives the roll its room; the rows
	 * in red, so that where they are drawn can be told from the roll's own
	 * background (issue 795) */
	roll.setSelectFirst(-1);
	roll.setSelectLast(-1);
	roll.setColors(QStringLiteral("{\"TasDefaultRow\":\"#ff0000\"}"));
	const int wholeWithout = roll.visibleRows();
	const int bar = 10, height = static_cast<int>(roll.height()), foot = height - bar;
	roll.setBarSpace(bar);
	const int whole = roll.visibleRows();
	/* the lowest line of the picture with a row's red on it, and whether any is under the bar */
	auto lowestRed = [&](bool &underBar) {
		const QImage picture = window.grabWindow();
		int lowest = -1;
		underBar = false;
		for (int y = 0; y < height; y++)
			for (int x = 0; x < static_cast<int>(roll.width()); x++)
				if (picture.pixelColor(x, y) == QColor(255, 0, 0))
				{
					lowest = y;
					if (y >= foot) underBar = true;
					break;
				}
		return lowest;
	};
	bool underBar = false;
	roll.setTopRow(0);
	int lowest = lowestRed(underBar);
	std::printf("bar along the foot: %d frames whole in view (%d without the bar), rows of %d pixels; from the first frame the rows "
	            "end at line %d, the bar begins at %d, %s\n",
	            whole, wholeWithout, h, lowest, foot, underBar ? "rows drawn under it" : "none under it");
	CHECK(whole > 3 && whole <= wholeWithout);
	CHECK(lowest >= 0 && lowest < foot && !underBar);
	/* the end of the frames, as the scroll bar down the side and the End key scroll to */
	roll.navigate(Qt::Key_End, false);
	roll.setSelectFirst(-1);
	roll.setSelectLast(-1);
	std::printf("at the end: frames %lld to %lld whole in view\n", static_cast<long long>(roll.topRow()),
	            static_cast<long long>(roll.topRow() + whole - 1));
	CHECK(roll.topRow() == 1000 - whole);
	lowest = lowestRed(underBar);
	std::printf("  the last frame's row ends at line %d, the bar begins at %d, %s\n", lowest, foot,
	            underBar ? "rows drawn under it" : "none under it");
	CHECK(lowest >= foot - h && lowest < foot && !underBar);
	roll.setBarSpace(0);

	/* an analog cell picked: Up and Down change its value (by ten with Shift)
	 * and do not move the picked frame; Page Down, Home and End still move it
	 * (user-decided, 2026-12-15). With no cell picked, Up moves the frame */
	{
		QStringList nudges;
		const auto nudged = QObject::connect(&roll, &chimera::qt::PianoRollItem::axisNudgeRequested, &roll,
			[&](const QString &how) { nudges << how; });
		roll.navigate(Qt::Key_Home, false);
		roll.navigate(Qt::Key_Down, false);
		roll.navigate(Qt::Key_Down, false);
		roll.setProperty("pickedRow", 2);
		roll.setProperty("pickedColumn", 3);
		firstPicked = lastPicked = -1;
		const bool upTaken = roll.navigate(Qt::Key_Up, false), downTaken = roll.navigate(Qt::Key_Down, false);
		const bool shiftUpTaken = roll.navigate(Qt::Key_Up, true), shiftDownTaken = roll.navigate(Qt::Key_Down, true);
		std::printf("an analog cell picked: Up, Down, Shift+Up, Shift+Down asked for \"%s\", the picked frames %lld to %lld\n",
			qPrintable(nudges.join(QStringLiteral("\", \""))), static_cast<long long>(firstPicked), static_cast<long long>(lastPicked));
		CHECK(upTaken && downTaken && shiftUpTaken && shiftDownTaken);
		CHECK(nudges == QStringList({QStringLiteral("up"), QStringLiteral("down"), QStringLiteral("up10"), QStringLiteral("down10")}));
		CHECK(firstPicked == -1 && lastPicked == -1);
		roll.navigate(Qt::Key_PageDown, false);
		std::printf("  Page Down picked frames %lld to %lld\n", static_cast<long long>(firstPicked), static_cast<long long>(lastPicked));
		CHECK(firstPicked > 2 && firstPicked == lastPicked);
		roll.navigate(Qt::Key_Home, false);
		CHECK(firstPicked == 0 && lastPicked == 0);
		roll.navigate(Qt::Key_End, false);
		CHECK(firstPicked == 999 && lastPicked == 999);
		CHECK(nudges.size() == 4);
		roll.setProperty("pickedRow", -1);
		roll.setProperty("pickedColumn", -1);
		roll.navigate(Qt::Key_Up, false);
		std::printf("  none picked: Up picked frames %lld to %lld\n", static_cast<long long>(firstPicked), static_cast<long long>(lastPicked));
		CHECK(firstPicked == 998 && lastPicked == 998 && nudges.size() == 4);
		QObject::disconnect(nudged);
		roll.setSelectFirst(-1);
		roll.setSelectLast(-1);
	}

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
