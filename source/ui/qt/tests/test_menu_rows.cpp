/* Every row of a tool window's menus starts its text in the same column
 * (issue 741): Macro Input's File > Recent stood to the right of the rows
 * around it. A submenu's row is made by its menu's delegate, which keeps a
 * column for pictures and ticks, while rows written out one by one had no
 * such column; and a row with a picture stood to the right of rows without
 * one. The windows with a Recent submenu (Macro Input, RAM Search, RAM Watch,
 * the Hex Editor) over the view models the program uses, in the program's
 * own style; each menu of their menu bars opened, and the text of each row
 * found where it is drawn. A ticked row's text may stand 2 pixels left of the
 * others, as the tick is 2 pixels narrower than a picture.
 *   test-menu-rows */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>

#include "chimera/vm/hex_editor_vm.hpp"
#include "chimera/vm/input_log.hpp"
#include "chimera/vm/macro_tool_vm.hpp"
#include "chimera/vm/piano_roll_vm.hpp"
#include "chimera/vm/ram_search_vm.hpp"
#include "chimera/vm/ram_watch_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "../menu_letters.hpp"
#include "../qml_view_model.hpp"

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

/* the first item of a name under an item */
QQuickItem *findNamed(QQuickItem *item, const QString &name)
{
	if (item->objectName() == name) return item;
	for (QQuickItem *child : item->childItems())
		if (QQuickItem *found = findNamed(child, name)) return found;
	return nullptr;
}

/* each menu of a window's menu bar opened in turn: where each row's text starts */
void checkMenus(QQuickWindow *window, const char *what)
{
	QObject *bar = window->property("menuBar").value<QObject *>();
	CHECK(bar != nullptr);
	if (bar == nullptr) return;
	/* the bar's menus, in their order */
	QList<QObject *> menus;
	for (QObject *o : bar->findChildren<QObject *>(Qt::FindDirectChildrenOnly))
		if (o->inherits("QQuickMenu")) menus.push_back(o);
	CHECK(menus.size() > 0);
	for (QObject *menu : menus)
	{
		const QString title = menu->property("title").toString().remove('&');
		QMetaObject::invokeMethod(menu, "open");
		CHECK(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 2000));
		QTest::qWait(50);
		qreal least = 1e9, most = -1e9;
		QString leftmost, rightmost;
		const int rows = menu->property("count").toInt();
		for (int i = 0; i < rows; i++)
		{
			QQuickItem *row = nullptr;
			QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, i));
			/* a divider, or a row not shown (it is given no height) */
			if (row == nullptr || !row->isVisible() || row->height() <= 0 || row->property("text").isNull()) continue;
			QQuickItem *label = findNamed(row, QStringLiteral("label"));
			if (label == nullptr || !label->isVisible()) continue;
			const qreal x = label->mapToItem(row, QPointF(0, 0)).x();
			/* a ticked row's text stands as far right as the others less the 2 pixels the tick is narrower */
			const qreal seen = row->property("checkable").toBool() ? x + 2 : x;
			const QString text = row->property("text").toString().remove('&');
			if (seen < least) least = seen, leftmost = text;
			if (seen > most) most = seen, rightmost = text;
		}
		std::printf("%s, %s: %d rows, text from x %.0f (\"%s\") to %.0f (\"%s\")\n", what, qPrintable(title), rows, least,
			qPrintable(leftmost), most, qPrintable(rightmost));
		CHECK(most - least <= 0.5);
		if (most - least > 0.5)
			std::fprintf(stderr, "  %s, %s: \"%s\" starts %.0f pixels right of \"%s\"\n", what, qPrintable(title), qPrintable(rightmost),
				most - least, qPrintable(leftmost));
		QMetaObject::invokeMethod(menu, "close");
		QTest::qWaitFor([&] { return !menu->property("visible").toBool(); }, 2000);
	}
}

QQuickWindow *show(QQmlApplicationEngine &engine, const char *qml)
{
	const int before = int(engine.rootObjects().size());
	engine.loadData(qml);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(before));
	if (window == nullptr) return nullptr;
	window->show();
	if (!QTest::qWaitForWindowExposed(window)) return nullptr;
	window->requestActivate();
	QTest::qWaitForWindowActive(window);
	return window;
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	/* the program's style, whose menu rows these are */
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	qt::MenuLetters menuLetters;
	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	vm::PianoRollViewModel roll(d, inputs, session);
	vm::MacroToolViewModel macros(d, roll, session);
	vm::RamSearchViewModel search(d, session);
	vm::RamWatchViewModel watches(d, session);
	vm::HexEditorViewModel hex(d, session);
	qt::QmlViewModel rollQml(roll), macrosQml(macros), searchQml(search), watchesQml(watches), hexQml(hex);
	/* a recent file in each window's Recent, so that the submenus have rows of their own */
	roll.recentMacros.set("/somewhere/a.chimeraMacro");
	search.recentFiles.set("/somewhere/a.wch");
	watches.recentFiles.set("/somewhere/b.wch");
	hex.recentTables.set("/somewhere/c.tbl");

	QQmlApplicationEngine engine;
	engine.rootContext()->setContextProperty(QStringLiteral("menuLetters"), &menuLetters);
	engine.rootContext()->setContextProperty(QStringLiteral("rollVm"), &rollQml);
	engine.rootContext()->setContextProperty(QStringLiteral("macrosVm"), &macrosQml);
	engine.rootContext()->setContextProperty(QStringLiteral("searchVm"), &searchQml);
	engine.rootContext()->setContextProperty(QStringLiteral("watchesVm"), &watchesQml);
	engine.rootContext()->setContextProperty(QStringLiteral("hexVm"), &hexQml);

	struct Window
	{
		const char *what, *qml;
	};
	for (const Window &w : {Window{"Macro Input", "import QtQuick\nimport \"qrc:/chimera\"\nMacroTool { vm: macrosVm; pianoRoll: rollVm }\n"},
			 Window{"RAM Search", "import QtQuick\nimport \"qrc:/chimera\"\nRamSearch { vm: searchVm }\n"},
			 Window{"RAM Watch", "import QtQuick\nimport \"qrc:/chimera\"\nRamWatch { vm: watchesVm }\n"},
			 Window{"Hex Editor", "import QtQuick\nimport \"qrc:/chimera\"\nHexEditor { vm: hexVm }\n"}})
	{
		QQuickWindow *window = show(engine, w.qml);
		CHECK(window != nullptr);
		if (window == nullptr)
		{
			std::fprintf(stderr, "%s did not open\n", w.what);
			continue;
		}
		checkMenus(window, w.what);
		window->hide();
	}

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
