/* A menu opens over the window it was opened from, every time (issue 755).
 * A menu is a window of its own (issue 593), which Qt makes the first time
 * the menu opens and then hides and shows again. Shown again, it comes back
 * where it last stood among the system's windows: a window brought to the
 * front since then, as TAStudio is when it is clicked after another window
 * (a Lua script's dialog, say), stays in front of it, and the menu shows only
 * where it reaches past that window. The window here is TAStudio's shape: a
 * window owned by the main window, a menu on its piano roll with a submenu
 * and a row with a tooltip, and a dialog of a script's beside it. Each time
 * the menu opens after the dialog and then TAStudio were brought to the
 * front, the menu, its submenu and the row's tooltip must be the frontmost
 * windows, in that order. It runs on an X server (x-server-run.py) and reads
 * the order of its windows from the X server; Xvfb has no window manager,
 * so the test brings a window to the front itself, as a desktop does when
 * the window is clicked. */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <xcb/xcb.h>

#include <cstdio>
#include <cstdlib>

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

const char *const kWindow = R"QML(
import QtQuick
import QtQuick.Controls
import "qrc:/chimera"
ApplicationWindow {
    id: main
    x: 0; y: 0; width: 500; height: 400; visible: true
    property alias tas: tas
    property alias script: script
    property alias rowMenu: rowMenu
    property alias macros: macros
    property alias tip: tas.tip
    function openRowMenu() { rowMenu.popup(roll, 60, 80) }
    // TAStudio: owned by the main window, a menu on its piano roll
    ApplicationWindow {
        id: tas
        title: "TAStudio"
        transientParent: main
        x: 300; y: 60; width: 500; height: 600; visible: true
        readonly property ToolTip tip: roll.ToolTip.toolTip
        Item { id: roll; anchors.fill: parent }
        Menu {
            id: rowMenu
            delegate: MenuEntry {}
            Action { text: "Set Markers" }
            Action { text: "Insert" }
            Action { text: "Insert # of Frames" }
            Action { text: "Clone" }
            Menu {
                id: macros
                title: "Recent Macros"
                Action { text: "jump.bk2m" }
            }
            MenuItem { objectName: "tipRow"; text: "Truncate Movie"; ToolTip.visible: hovered; ToolTip.text: "Removes every frame after this one" }
            Action { text: "Branch" }
        }
    }
    // a Lua script's dialog, owned by the main window as Chimera's are
    ApplicationWindow {
        id: script
        title: "Input word"
        transientParent: main
        x: 520; y: 120; width: 260; height: 160; visible: true
    }
}
)QML";

QPoint middle(QQuickItem *item)
{
	return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
}

/* the windows the X server shows, frontmost first */
QList<xcb_window_t> shownFrontFirst()
{
	QList<xcb_window_t> out;
	auto *x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
	if (x11 == nullptr) return out;
	xcb_connection_t *c = x11->connection();
	const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(c)).data->root;
	xcb_query_tree_reply_t *tree = xcb_query_tree_reply(c, xcb_query_tree(c, root), nullptr);
	if (tree == nullptr) return out;
	const xcb_window_t *kids = xcb_query_tree_children(tree);
	/* the server lists them back to front */
	for (int i = xcb_query_tree_children_length(tree) - 1; i >= 0; i--)
	{
		xcb_get_window_attributes_reply_t *a = xcb_get_window_attributes_reply(c, xcb_get_window_attributes(c, kids[i]), nullptr);
		if (a != nullptr && a->map_state == XCB_MAP_STATE_VIEWABLE) out.append(kids[i]);
		std::free(a);
	}
	std::free(tree);
	return out;
}

/* the window of a menu or of a tooltip, by its rows or its text */
QQuickWindow *windowOf(QObject *popup)
{
	auto *item = qobject_cast<QQuickItem *>(popup->property("contentItem").value<QObject *>());
	return item != nullptr ? item->window() : nullptr;
}

/* these windows are shown and the frontmost, in this order */
bool frontmost(const QList<QWindow *> &windows, const char *what)
{
	const QList<xcb_window_t> shown = shownFrontFirst();
	bool ok = shown.size() >= windows.size();
	QByteArray said;
	for (qsizetype i = 0; i < windows.size(); i++)
	{
		const qsizetype at = windows[i] != nullptr ? shown.indexOf(xcb_window_t(windows[i]->winId())) : -1;
		said += " " + QByteArray::number(at);
		if (at != i) ok = false;
	}
	std::printf("  %s: places from the front%s, of %lld shown: %s\n", what, said.constData(), static_cast<long long>(shown.size()), ok ? "frontmost" : "NOT FRONTMOST");
	return ok;
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	if (qGuiApp->nativeInterface<QNativeInterface::QX11Application>() == nullptr)
	{
		std::printf("SKIP: not on an X server\n");
		return 77;
	}
	QQmlApplicationEngine engine;
	engine.loadData(kWindow);
	auto *main = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(main != nullptr);
	if (main == nullptr) return 1;
	auto *tas = main->property("tas").value<QQuickWindow *>();
	auto *script = main->property("script").value<QQuickWindow *>();
	QObject *rowMenu = main->property("rowMenu").value<QObject *>();
	QObject *macros = main->property("macros").value<QObject *>();
	QObject *tip = main->property("tip").value<QObject *>();
	CHECK(tas != nullptr && script != nullptr && rowMenu != nullptr && macros != nullptr && tip != nullptr);
	if (tas == nullptr || script == nullptr || rowMenu == nullptr || macros == nullptr || tip == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(main) && QTest::qWaitForWindowExposed(tas) && QTest::qWaitForWindowExposed(script));

	/* a window brought to the front, as a desktop does with the window clicked */
	auto front = [](QWindow *w) {
		w->raise();
		w->requestActivate();
		const bool active = QTest::qWaitForWindowActive(w);
		if (!active) std::printf("  %s did not become active\n", qPrintable(w->title()));
		CHECK(active);
		QTest::qWait(100);
	};
	auto rowOf = [](QObject *menu, const QString &text) -> QQuickItem * {
		for (int i = 0; i < menu->property("count").toInt(); i++)
		{
			QQuickItem *item = nullptr;
			QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
			if (item != nullptr && (item->property("text").toString() == text || item->objectName() == text)) return item;
		}
		return nullptr;
	};

	for (int round = 1; round <= 3; round++)
	{
		std::printf("round %d\n", round);
		/* the script's dialog, then TAStudio, brought to the front: after the
		 * first round, both were in front of the menu's hidden window */
		front(script);
		front(tas);
		CHECK(frontmost({tas}, "TAStudio, in front"));

		QMetaObject::invokeMethod(main, "openRowMenu");
		CHECK(QTest::qWaitFor([&] { return rowMenu->property("opened").toBool(); }, 2000));
		QTest::qWait(100);
		QQuickWindow *menuWindow = windowOf(rowMenu);
		CHECK(menuWindow != nullptr && menuWindow != tas);
		CHECK(frontmost({menuWindow, tas}, "the menu"));

		/* its submenu, over it */
		QQuickItem *macrosRow = rowOf(rowMenu, QStringLiteral("Recent Macros"));
		CHECK(macrosRow != nullptr && menuWindow != nullptr);
		if (macrosRow != nullptr && menuWindow != nullptr)
		{
			QTest::mouseMove(menuWindow, middle(macrosRow));
			QTest::mouseClick(menuWindow, Qt::LeftButton, Qt::NoModifier, middle(macrosRow));
			CHECK(QTest::qWaitFor([&] { return macros->property("opened").toBool(); }, 2000));
			QTest::qWait(100);
			CHECK(frontmost({windowOf(macros), menuWindow, tas}, "the submenu"));
		}

		/* a row's tooltip, over the menu */
		QQuickItem *tipRow = rowOf(rowMenu, QStringLiteral("tipRow"));
		CHECK(tipRow != nullptr && menuWindow != nullptr);
		if (tipRow != nullptr && menuWindow != nullptr)
		{
			QTest::mouseMove(menuWindow, middle(tipRow));
			CHECK(QTest::qWaitFor([&] { return tip->property("opened").toBool() && !macros->property("visible").toBool(); }, 3000));
			QTest::qWait(100);
			QQuickWindow *tipWindow = windowOf(tip);
			CHECK(tipWindow != nullptr && tipWindow != menuWindow);
			CHECK(frontmost({tipWindow, menuWindow, tas}, "the row's tooltip"));
		}
		QMetaObject::invokeMethod(rowMenu, "close");
		CHECK(QTest::qWaitFor([&] { return !rowMenu->property("visible").toBool() && !tip->property("visible").toBool(); }, 2000));
	}

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
