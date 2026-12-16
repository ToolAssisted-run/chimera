/* TAStudio's Branches and Markers lists (RollTable.qml): a click picks a row,
 * Ctrl+click picks one more or lets one go, Shift+click picks every row from
 * the row clicked before, as a Windows list does, so many branches or
 * markers can be removed at once (issue 494). The window is told the row
 * clicked, and a row the window picks is the only one picked. The rows, the
 * picked ones among them, end where the scroll bar down the side begins
 * (issue 724). */
#include <QFont>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <cstdio>

#include "rows_and_bar.hpp"

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

const char *const kWindow = R"(
import QtQuick
import QtQuick.Controls
import "qrc:/chimera"
ApplicationWindow {
    width: 300; height: 300; visible: true
    property string told: ""
    ListModel {
        id: rows
        ListElement { name: "a" } ListElement { name: "b" } ListElement { name: "c" } ListElement { name: "d" }
        ListElement { name: "e" } ListElement { name: "f" } ListElement { name: "g" } ListElement { name: "h" }
    }
    RollTable {
        objectName: "table"
        anchors.fill: parent
        model: rows
        columns: [{ title: "Name", width: 200 }]
        cellText: (roles, row, column) => roles.name
        cellColor: (roles, row, column) => row === 0 ? "#E4DCFA" : row === 1 ? "#382B4A" : ""
        rollColor: (role) => role === "RollSelection" ? "#094771" : role === "RollSelectionText" ? "#FFFFFF" : ""
        // as TAStudio's: the row clicked is the window's row
        onClicked: (row, column) => { told += (told === "" ? "" : ",") + row; current = row }
    }
}
)";

QString picked(QObject *table)
{
	QStringList out;
	for (const QVariant &v : table->property("selection").toList()) out << QString::number(v.toInt());
	return out.join(QLatin1Char(','));
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	/* the window's own style: the system's default one (Windows') is not in the bundle */
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	QQmlApplicationEngine engine;
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(window));
	auto *table = window->findChild<QQuickItem *>(QStringLiteral("table"));
	CHECK(table != nullptr);
	if (table == nullptr) return 1;
	const int h = table->property("rowHeight").toInt();
	CHECK(h > 5);
	/* the lists' text is 11 pixels on every system, not points, which a Mac
	 * counts at 72 an inch and Windows at 96 (issue 539) */
	CHECK(table->property("cellFont").value<QFont>().pixelSize() == 11);
	/* the middle of a row: below the list's edge and the column titles */
	auto click = [&](int row, Qt::KeyboardModifiers mods) {
		QTest::mouseClick(window, Qt::LeftButton, mods, QPoint(60, 1 + h + row * h + h / 2));
		QTest::qWait(20);
	};
	auto current = [&] { return table->property("current").toInt(); };

	click(1, Qt::NoModifier);
	CHECK(picked(table) == QStringLiteral("1") && current() == 1);
	click(3, Qt::ControlModifier);
	CHECK(picked(table) == QStringLiteral("1,3") && current() == 3);
	/* from the row clicked before (3) to this one */
	click(5, Qt::ShiftModifier);
	CHECK(picked(table) == QStringLiteral("3,4,5") && current() == 5);
	/* and again from 3, not from 5 */
	click(1, Qt::ShiftModifier);
	CHECK(picked(table) == QStringLiteral("1,2,3") && current() == 1);
	/* Ctrl lets one go; the window's row is the last one still picked */
	click(1, Qt::ControlModifier);
	CHECK(picked(table) == QStringLiteral("2,3") && current() == 3);
	click(2, Qt::ControlModifier);
	click(3, Qt::ControlModifier);
	CHECK(picked(table).isEmpty() && current() == -1);
	CHECK(window->property("told").toString() == QStringLiteral("1,3,5,1,3,3,-1"));
	/* a plain click picks one again */
	click(6, Qt::NoModifier);
	CHECK(picked(table) == QStringLiteral("6") && current() == 6);
	/* a row the window picks (a branch made) is the only one picked */
	click(4, Qt::ControlModifier);
	CHECK(picked(table) == QStringLiteral("6,4"));
	table->setProperty("current", 0);
	CHECK(picked(table) == QStringLiteral("0"));
	/* the rows, the one picked among them, stop at the scroll bar down the side, cells and all (issue 724) */
	QQuickItem *list = nullptr;
	for (QQuickItem *child : table->childItems())
		if (child->inherits("QQuickListView")) list = child;
	CHECK(list != nullptr);
	if (list != nullptr)
	{
		CHECK(rows_and_bar::rowsUnderBar(list, "a branch list", true) == 0);
		/* a selected coloured row uses the solid RollSelection colour instead
		 * of a faint blend over its base colour, while an unselected coloured
		 * row keeps its own colour (owner, 2026-12-16, issue 850) */
		auto cellColor = [&](int rowIndex) -> QColor {
			QQuickItem *row = rows_and_bar::rowAt(list, rowIndex);
			if (row == nullptr) return QColor();
			for (QQuickItem *child : row->childItems())
				if (child->inherits("QQuickRectangle")) return child->property("color").value<QColor>();
			return QColor();
		};
		CHECK(cellColor(0) == QColor(0x09, 0x47, 0x71));
		CHECK(cellColor(1) == QColor(0x38, 0x2B, 0x4A));
	}

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
