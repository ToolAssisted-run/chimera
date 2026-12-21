/* Lua Console > Help > Lua Functions List (issue 861): columns resize by
 * dragging their heading edges, headings stay aligned inside the list box and
 * move sideways with the rows, rows and cell text never draw under the
 * vertical or horizontal scroll bars, a narrow window keeps the vertical
 * scroll bar and its handle inside the window while showing a horizontal
 * scroll bar, and nothing of the rows shows through under either bar in
 * light or dark palettes.
 *   test-lua-functions-window */
#include <QGuiApplication>
#include <QPalette>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStyleHints>
#include <QTest>

#include <cmath>
#include <cstdio>
#include <functional>

#include "chimera/vm/lua_bridge.hpp"
#include "chimera/vm/lua_console_vm.hpp"
#include "../qml_view_model.hpp"
#include "../translations.hpp"
#include "rows_and_bar.hpp"

using namespace chimera;

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

class QtDispatcher : public vm::Dispatcher
{
public:
	explicit QtDispatcher(QObject *context) : context_(context) {}
	void post(std::function<void()> fn) override { QMetaObject::invokeMethod(context_, std::move(fn), Qt::QueuedConnection); }

private:
	QObject *context_;
};

int qmlWarnings = 0;
void countWarnings(QtMsgType type, const QMessageLogContext &, const QString &message)
{
	std::fprintf(stderr, "%s\n", qPrintable(message));
	if (type != QtDebugMsg && type != QtInfoMsg && message.contains(QLatin1String("qrc:/"))) qmlWarnings++;
}

QQuickItem *findNamed(QQuickItem *item, const QString &name)
{
	if (item == nullptr) return nullptr;
	if (item->objectName() == name) return item;
	for (QQuickItem *child : item->childItems())
		if (QQuickItem *found = findNamed(child, name)) return found;
	return nullptr;
}

void dragEdge(QQuickWindow *window, QQuickItem *heading, int dx)
{
	QQuickItem *edge = findNamed(heading, QStringLiteral("columnEdge"));
	CHECK(edge != nullptr);
	if (edge == nullptr) return;
	QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 50);
	const QPoint grab = edge->mapToScene(QPointF(edge->width() / 2, edge->height() / 2)).toPoint();
	QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, grab);
	QTest::mouseMove(window, grab + QPoint(dx / 2, 0));
	QTest::mouseMove(window, grab + QPoint(dx, 0));
	QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, grab + QPoint(dx, 0));
}

const char *const kConsole = R"QML(
import QtQuick
import "qrc:/chimera"
LuaConsole {
    vm: consoleVm
    visible: false
}
)QML";

} // namespace

int main(int argc, char **argv)
{
	qInstallMessageHandler(countWarnings);
	QGuiApplication app(argc, argv);
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	CHECK(qt::useLanguage(app, QStringLiteral("en")));

	QtDispatcher d(&app);
	vm::LuaBridge lua;
	vm::LuaConsoleViewModel console(d, lua);
	qt::QmlViewModel consoleQml(console);

	QQmlApplicationEngine engine;
	engine.rootContext()->setContextProperty(QStringLiteral("consoleVm"), &consoleQml);
	engine.loadData(kConsole);
	auto *consoleWin = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(consoleWin != nullptr);
	if (consoleWin == nullptr) return 1;
	auto *fnWin = consoleWin->findChild<QQuickWindow *>(QStringLiteral("luaFunctionsListWindow"));
	CHECK(fnWin != nullptr);
	if (fnWin == nullptr) return 1;
	fnWin->show();
	CHECK(QTest::qWaitForWindowExposed(fnWin));

	QQuickItem *list = findNamed(fnWin->contentItem(), QStringLiteral("luaFunctionsList"));
	QQuickItem *headings = findNamed(fnWin->contentItem(), QStringLiteral("luaFunctionsHeadings"));
	QQuickItem *heading[5] = {};
	for (int i = 0; i < 5; i++) heading[i] = findNamed(fnWin->contentItem(), QStringLiteral("luaFunctionsHeading%1").arg(i));
	CHECK(list != nullptr && headings != nullptr);
	for (int i = 0; i < 5; i++) CHECK(heading[i] != nullptr);
	if (list == nullptr || headings == nullptr || heading[0] == nullptr || heading[2] == nullptr || heading[4] == nullptr) return 1;
	CHECK(QTest::qWaitFor([&] { return list->property("count").toInt() > 50 && rows_and_bar::rowAt(list, 0) != nullptr; }, 5000));

	QQuickItem *down = rows_and_bar::barOf(list);
	QQuickItem *across = rows_and_bar::acrossOf(list);
	CHECK(down != nullptr && across != nullptr);
	if (down == nullptr || across == nullptr) return 1;

	/* 1. On open: all 5 columns fit inside the list box (aligned upper-right, no horizontal bar yet),
	 * vertical scroll bar sits inside the window, and no row text extends under the vertical bar */
	const qreal columnsAtOpen = fnWin->property("columnsWidth").toReal();
	const qreal headingsRight = headings->mapToScene(QPointF(headings->width(), 0)).x();
	const qreal listRight = list->mapToScene(QPointF(list->width(), 0)).x();
	std::printf("Lua Functions opens %dx%d: %d entries, columns=%.0f, list=%.0f, bar=%.0f, headingsRight=%.1f, listRight=%.1f, across=%d\n",
		fnWin->width(), fnWin->height(), list->property("count").toInt(), columnsAtOpen, list->width(), down->width(),
		headingsRight, listRight, across->isVisible() ? 1 : 0);
	CHECK(!across->isVisible());
	CHECK(columnsAtOpen <= list->width() - down->width() + 0.5);
	CHECK(std::abs(headingsRight - listRight) <= 1.0);
	CHECK(listRight <= fnWin->width() - 7.0);
	CHECK(rows_and_bar::rowsUnderBar(list, "Lua Functions, as it opens", true) == 0);
	CHECK(rows_and_bar::seenUnderBars(list, "Lua Functions, as it opens") == 0);

	/* 2. Resizing columns by dragging a heading's right edge updates heading + cells together and shows horizontal bar */
	QQuickItem *firstRow = rows_and_bar::rowAt(list, 0);
	QQuickItem *cell2 = findNamed(firstRow, QStringLiteral("luaFunctionsCell2"));
	QQuickItem *cell3 = findNamed(firstRow, QStringLiteral("luaFunctionsCell3"));
	CHECK(cell2 != nullptr && cell3 != nullptr);
	if (cell2 != nullptr && cell3 != nullptr)
	{
		const qreal wasW = heading[2]->width();
		dragEdge(fnWin, heading[2], 140);
		CHECK(QTest::qWaitFor([&] { return heading[2]->width() > wasW + 100 && std::abs(cell2->width() - heading[2]->width()) < 0.5; }, 2000));
		CHECK(QTest::qWaitFor([&] { return std::abs(heading[3]->x() - (heading[2]->x() + heading[2]->width())) < 0.5
			&& std::abs(cell3->x() - heading[3]->x()) < 0.5; }, 2000));
		CHECK(QTest::qWaitFor([&] { return across->isVisible(); }, 2000));
		CHECK(rows_and_bar::sideways(list, headings, "Lua Functions, widened column") == 0);
		CHECK(rows_and_bar::rowsUnderBar(list, "Lua Functions, widened column", true) == 0);
		CHECK(rows_and_bar::seenUnderBars(list, "Lua Functions, widened column") == 0);
		dragEdge(fnWin, heading[2], -140);
		CHECK(QTest::qWaitFor([&] { return std::abs(heading[2]->width() - wasW) < 2.0; }, 2000));
	}

	/* 3. Clicking a column heading still sorts (toggles ascending/descending on column 1) */
	QQuickItem *cell1Before = findNamed(rows_and_bar::rowAt(list, 0), QStringLiteral("luaFunctionsCell1"));
	const QString firstLibBefore = cell1Before ? cell1Before->property("text").toString() : QString();
	const QPoint h1Center = heading[1]->mapToScene(QPointF(heading[1]->width() / 2, heading[1]->height() / 2)).toPoint();
	QTest::mouseClick(fnWin, Qt::LeftButton, Qt::NoModifier, h1Center);
	CHECK(QTest::qWaitFor([&] {
		QQuickItem *c = findNamed(rows_and_bar::rowAt(list, 0), QStringLiteral("luaFunctionsCell1"));
		return c != nullptr && c->property("text").toString() != firstLibBefore;
	}, 2000));

	/* 4. Narrow window: vertical scroll bar and its thumb stay inside the window, horizontal scroll bar appears,
	 * rows scroll sideways and vertically without drawing under either scroll bar */
	fnWin->resize(280, 240);
	QTest::qWait(200);
	const QRectF downScene(down->mapToScene(QPointF(0, 0)), down->size());
	auto *thumb = down->property("contentItem").value<QQuickItem *>();
	const QRectF thumbScene = thumb ? QRectF(thumb->mapToScene(QPointF(0, 0)), thumb->size()) : QRectF();
	std::printf("Lua Functions narrow %dx%d: list=%.0fx%.0f, bar=[%.1f..%.1f], thumb=[%.1f..%.1f, %.1f..%.1f], across=%d\n",
		fnWin->width(), fnWin->height(), list->width(), list->height(),
		downScene.left(), downScene.right(), thumbScene.left(), thumbScene.right(), thumbScene.top(), thumbScene.bottom(),
		across->isVisible() ? 1 : 0);
	CHECK(down->isVisible());
	CHECK(downScene.right() <= fnWin->width() + 0.5 && downScene.left() >= 0);
	CHECK(thumb != nullptr && thumb->isVisible() && thumbScene.width() >= 4.0 && thumbScene.height() >= 4.0
		&& thumbScene.right() <= fnWin->width() + 0.5 && thumbScene.bottom() <= downScene.bottom() + 0.5);
	CHECK(across->isVisible());
	CHECK(rows_and_bar::sideways(list, headings, "Lua Functions, narrow") == 0);
	CHECK(rows_and_bar::rowsUnderBar(list, "Lua Functions, narrow", true) == 0);
	CHECK(rows_and_bar::seenUnderBars(list, "Lua Functions, narrow") == 0);

	/* 5. Dark palette: underBars follows palette.base and nothing of the rows shows under either bar */
	QPalette dark;
	dark.setColor(QPalette::Window, QColor(0x2d, 0x2d, 0x2d));
	dark.setColor(QPalette::WindowText, QColor(0xf0, 0xf0, 0xf0));
	dark.setColor(QPalette::Base, QColor(0x1b, 0x1b, 0x1b));
	dark.setColor(QPalette::AlternateBase, QColor(0x26, 0x26, 0x26));
	dark.setColor(QPalette::Text, QColor(0xf0, 0xf0, 0xf0));
	dark.setColor(QPalette::Button, QColor(0x33, 0x33, 0x33));
	dark.setColor(QPalette::ButtonText, QColor(0xf0, 0xf0, 0xf0));
	dark.setColor(QPalette::Mid, QColor(0x5a, 0x5a, 0x5a));
	dark.setColor(QPalette::Dark, QColor(0x80, 0x80, 0x80));
	dark.setColor(QPalette::Highlight, QColor(0x2a, 0x6f, 0xc9));
	dark.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
	QGuiApplication::setPalette(dark);
	QQmlApplicationEngine darkEngine;
	darkEngine.rootContext()->setContextProperty(QStringLiteral("consoleVm"), &consoleQml);
	darkEngine.loadData(kConsole);
	auto *darkConsole = qobject_cast<QQuickWindow *>(darkEngine.rootObjects().value(0));
	auto *darkFnWin = darkConsole ? darkConsole->findChild<QQuickWindow *>(QStringLiteral("luaFunctionsListWindow")) : nullptr;
	CHECK(darkFnWin != nullptr);
	if (darkFnWin != nullptr)
	{
		darkFnWin->show();
		CHECK(QTest::qWaitForWindowExposed(darkFnWin));
		darkFnWin->resize(280, 240);
		QTest::qWait(200);
		QQuickItem *darkList = findNamed(darkFnWin->contentItem(), QStringLiteral("luaFunctionsList"));
		CHECK(darkList != nullptr);
		if (darkList != nullptr)
		{
			CHECK(darkList->property("underBars").value<QColor>() == dark.color(QPalette::Base));
			CHECK(rows_and_bar::seenUnderBars(darkList, "Lua Functions, narrow, dark palette") == 0);
		}
	}

	std::printf("QML warnings: %d\n", qmlWarnings);
	CHECK(qmlWarnings == 0);
	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
