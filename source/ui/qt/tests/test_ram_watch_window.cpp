/* RAM Watch's window over the view model the program uses: a separator
 * spans its row with no column lines through its text, and Edit Separator
 * starts from the separator's text (issue 690); Edit > Undo and Redo take a
 * change to the list back and do it again, on Ctrl+Z, Ctrl+Y and
 * Ctrl+Shift+Z, and the history goes with the window (issue 682). The rows,
 * a watch picked among them, end where the scroll bar begins (issue 724).
 * With every column shown, wider than the window, a scroll bar along the
 * bottom scrolls the rows and their headings sideways to the last column,
 * and the last of many rows scrolls above that bar (issue 796); wherever it
 * is scrolled, nothing of the rows is seen under either bar (issue 826).
 * The keys are real ones, through Qt's test module.
 *   test-ram-watch-window */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <cstdio>
#include <functional>
#include <string>

#include "chimera/vm/input_log.hpp"
#include "chimera/vm/ram_watch_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "../qml_view_model.hpp"
#include "rows_and_bar.hpp"

using namespace chimera;

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

/* the view models' work, into Qt's event loop, as the window has it */
class QtDispatcher : public vm::Dispatcher
{
public:
	explicit QtDispatcher(QObject *context) : context_(context) {}
	void post(std::function<void()> fn) override { QMetaObject::invokeMethod(context_, std::move(fn), Qt::QueuedConnection); }

private:
	QObject *context_;
};

const char *const kWindow = R"(
import QtQuick
import "qrc:/chimera"
RamWatch { vm: watches; visible: true }
)";

/* the column lines drawn over a row of the list, and shown */
int linesIn(QQuickItem *item)
{
	int n = item->objectName() == QLatin1String("columnLine") && item->isVisible() && item->width() > 0 ? 1 : 0;
	for (QQuickItem *child : item->childItems()) n += linesIn(child);
	return n;
}

QQuickItem *rowOf(QObject *list, int index)
{
	QQuickItem *row = nullptr;
	QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, index));
	return row;
}

std::string noteOf(vm::RamWatchViewModel &watches, int64_t row)
{
	std::string t;
	vm::fromValue(watches.rowLists()[0].model->cell(row, 6), t);
	return t;
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	/* the program's own style, whose scroll bars are measured here (issue 826) */
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	vm::RamWatchViewModel watches(d, session);
	qt::QmlViewModel watchesQml(watches);
	std::string error;

	/* a watch, a separator under it, and another watch */
	CHECK(watches.run("add", {std::string("RAM"), int64_t{16}, int64_t{1}, int64_t{0}, false, std::string("lives")}, error).has_value());
	CHECK(watches.run("addSeparator", {std::string("Player two")}, error).has_value());
	CHECK(watches.run("add", {std::string("RAM"), int64_t{32}, int64_t{2}, int64_t{2}, false, std::string("score")}, error).has_value());

	QQmlApplicationEngine engine;
	engine.rootContext()->setContextProperty(QStringLiteral("watches"), &watchesQml);
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(window));
	window->requestActivate();
	CHECK(QTest::qWaitForWindowActive(window));
	QObject *list = window->findChild<QObject *>(QStringLiteral("ramWatchList"));
	CHECK(list != nullptr);
	if (list == nullptr) return 1;
	QTest::qWait(100);

	/* the columns' lines go down a watch's row, and not through a separator's */
	QQuickItem *watchRow = rowOf(list, 0), *separatorRow = rowOf(list, 1);
	CHECK(watchRow != nullptr && separatorRow != nullptr);
	if (watchRow == nullptr || separatorRow == nullptr) return 1;
	const int watchLines = linesIn(watchRow), separatorLines = linesIn(separatorRow);
	std::printf("column lines: %d over a watch's row, %d over a separator's\n", watchLines, separatorLines);
	CHECK(watchLines > 0);
	CHECK(separatorLines == 0);

	/* the rows, a watch picked among them, end where the scroll bar down the side begins (issue 724) */
	CHECK(watches.run("select", {int64_t{0}, std::string("only")}, error).has_value());
	CHECK(rows_and_bar::rowsUnderBar(qobject_cast<QQuickItem *>(list), "RAM Watch's list") == 0);

	/* Edit Separator (Ctrl+E on a separator) starts from its text */
	QObject *prompt = window->findChild<QObject *>(QStringLiteral("separatorPrompt"));
	QObject *promptText = window->findChild<QObject *>(QStringLiteral("separatorText"));
	CHECK(prompt != nullptr && promptText != nullptr);
	if (prompt == nullptr || promptText == nullptr) return 1;
	CHECK(watches.run("select", {int64_t{1}, std::string("only")}, error).has_value());
	QTest::keyClick(window, Qt::Key_E, Qt::ControlModifier);
	CHECK(QTest::qWaitFor([&] { return prompt->property("visible").toBool(); }, 2000));
	std::printf("Edit Separator opened with \"%s\"\n", promptText->property("text").toString().toStdString().c_str());
	CHECK(promptText->property("text").toString() == QStringLiteral("Player two"));
	QMetaObject::invokeMethod(prompt, "close");
	CHECK(QTest::qWaitFor([&] { return !prompt->property("visible").toBool(); }, 2000));
	window->requestActivate();
	CHECK(QTest::qWaitForWindowActive(window));

	/* an Edit menu, with Undo and Redo in it */
	QObject *editMenu = window->findChild<QObject *>(QStringLiteral("ramWatchEditMenu"));
	std::printf("Edit menu: %s, titled \"%s\"\n", editMenu ? "found" : "not found",
		editMenu ? editMenu->property("title").toString().toStdString().c_str() : "");
	/* (titled by its key here: the test loads no language) */
	CHECK(editMenu != nullptr && editMenu->property("title").toString() == QStringLiteral("common.edit"));
	QObject *undo = window->findChild<QObject *>(QStringLiteral("ramWatchUndo")), *redo = window->findChild<QObject *>(QStringLiteral("ramWatchRedo"));
	CHECK(undo != nullptr && redo != nullptr);

	/* Ctrl+Z takes the last change back, Ctrl+Y and Ctrl+Shift+Z do it again */
	CHECK(watches.run("select", {int64_t{0}, std::string("only")}, error).has_value());
	CHECK(watches.run("removeSelected", {}, error).has_value());
	CHECK(watches.count.get() == 2 && noteOf(watches, 0) == "Player two");
	CHECK(undo != nullptr && undo->property("enabled").toBool());
	QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
	CHECK(QTest::qWaitFor([&] { return watches.count.get() == 3; }, 2000));
	CHECK(noteOf(watches, 0) == "lives" && watches.canRedo.get());
	QTest::keyClick(window, Qt::Key_Y, Qt::ControlModifier);
	CHECK(QTest::qWaitFor([&] { return watches.count.get() == 2; }, 2000));
	QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
	CHECK(QTest::qWaitFor([&] { return watches.count.get() == 3; }, 2000));
	QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
	CHECK(QTest::qWaitFor([&] { return watches.count.get() == 2; }, 2000));
	std::printf("Ctrl+Z, Ctrl+Y, Ctrl+Z, Ctrl+Shift+Z: %lld rows, undo %s\n", static_cast<long long>(watches.count.get()),
		watches.canUndo.get() ? "offered" : "not offered");

	/* the columns the window opens with fit it: no bar along the bottom. Every
	 * column shown, and many watches: the columns are wider than the window,
	 * and a bar along the bottom scrolls them (issue 796) */
	QQuickItem *listItem = qobject_cast<QQuickItem *>(list);
	QQuickItem *headings = window->findChild<QQuickItem *>(QStringLiteral("ramWatchHeadings"));
	QQuickItem *across = rows_and_bar::acrossOf(listItem);
	CHECK(headings != nullptr && across != nullptr);
	if (headings == nullptr || across == nullptr) return 1;
	std::printf("the columns the window opens with: %.0f pixels wide in a list of %.0f, %s along the bottom\n",
	            window->property("columnsWidth").toReal(), listItem->width(), across->isVisible() ? "a bar" : "no bar");
	CHECK(!across->isVisible());
	for (int i = 0; i < 40; i++)
		CHECK(watches.run("add", {std::string("RAM"), int64_t{64 + i}, int64_t{1}, int64_t{0}, false, std::string("more")}, error).has_value());
	watches.hiddenColumns.set("");
	CHECK(QTest::qWaitFor([&] { return across->isVisible(); }, 2000));
	QTest::qWait(50);
	std::printf("every column: %.0f pixels wide in a list of %.0f, %s along the bottom, %d rows\n",
	            window->property("columnsWidth").toReal(), listItem->width(), across->isVisible() ? "a bar" : "no bar",
	            listItem->property("count").toInt());
	CHECK(rows_and_bar::sideways(listItem, headings, "RAM Watch's list") == 0);
	CHECK(rows_and_bar::rowsUnderBar(listItem, "RAM Watch's list, every column") == 0);
	/* and wherever it is scrolled, nothing of the rows is seen under either bar (issue 826) */
	CHECK(rows_and_bar::seenUnderBars(listItem, "RAM Watch's list, every column") == 0);
	/* the columns hidden again: they fit, and the bar goes */
	watches.hiddenColumns.set("Prev,Diff,Type");
	CHECK(QTest::qWaitFor([&] { return !across->isVisible(); }, 2000));

	/* the window gone, the history goes with it */
	window->setVisible(false);
	CHECK(QTest::qWaitFor([&] { return !watches.canUndo.get() && !watches.canRedo.get(); }, 2000));

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
