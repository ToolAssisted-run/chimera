/* A menu's own window, and a tooltip's over a menu's row, give back what
 * they draw with once hidden, and draw again when shown (issue 687). Qt
 * keeps a popup's window, hidden, for the whole session once the popup has
 * opened, and by default a hidden window keeps its graphics device, its
 * swap chain, its scene and its drawing thread; on Windows the device is a
 * Direct3D 11 device of its own. So every menu ever opened, in any window,
 * kept one more, and people with many tool windows open saw menus come up
 * invisible. Here six menus and a tooltip are opened and closed, and none
 * may keep a device once hidden; a menu opened again must draw.
 *
 * It needs Qt's graphics devices, not the software drawing the other window
 * tests use, and Qt's threaded drawing, as on Windows: it runs on an X
 * server (x-server-run.py) with OpenGL (Mesa's llvmpipe where there is no
 * card), and is skipped where Qt gets no device. */
#include "../popup_graphics.hpp"
#include "../theme_palette.hpp"

#include <QGuiApplication>
#include <QImage>
#include <QPointer>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <cstdio>
#include <vector>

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
    width: 600; height: 300; visible: true
    property alias m0: m0
    property alias m1: m1
    property alias m2: m2
    property alias m3: m3
    property alias m4: m4
    property alias m5: m5
    property alias tip: tip
    menuBar: MenuBar {
        Menu { id: m0; title: "File"; Action { text: "Open Project..." } Action { text: "Close" } }
        Menu { id: m1; title: "System"; Action { text: "Reboot" } }
        Menu { id: m2; title: "View"; Action { text: "Zoom" } }
        Menu {
            id: m3
            title: "Config"
            Action { text: "Paths..." }
            MenuEntry {
                id: row
                text: "Display..."
                // the style's tooltip, over a row of a menu's window: a window of its own (issue 756)
                ToolTip { id: tip; parent: row; text: "a tooltip over a menu's row" }
            }
        }
        Menu { id: m4; title: "Tools"; Action { text: "RAM Watch" } }
        Menu { id: m5; title: "Help"; Action { text: "About" } }
    }
}
)QML";

QQuickWindow *ownWindow(QObject *popup)
{
	auto *content = popup->property("contentItem").value<QQuickItem *>();
	return content != nullptr ? content->window() : nullptr;
}

/* a popup opened, drawn in a window of its own, and closed again; that window */
QQuickWindow *openAndClose(QObject *popup, QQuickWindow *main)
{
	QMetaObject::invokeMethod(popup, "open");
	CHECK(QTest::qWaitFor([&] { return popup->property("opened").toBool(); }, 3000));
	const QPointer<QQuickWindow> w = ownWindow(popup);
	CHECK(w != nullptr && w != main);
	if (w.isNull() || w == main) return nullptr;
	CHECK(QTest::qWaitFor([&] { return w->isExposed() && w->rhi() != nullptr; }, 3000));
	/* it drew: a picture of the window, in the colour it is opaque in (issue 687) */
	const QImage picture = w->grabWindow();
	CHECK(!picture.isNull());
	if (!picture.isNull())
		CHECK(picture.pixelColor(picture.width() - 4, picture.height() / 2).rgb() == w->color().rgb());
	QMetaObject::invokeMethod(popup, "close");
	CHECK(QTest::qWaitFor([&] { return w.isNull() || !w->isVisible(); }, 3000));
	QTest::qWait(50);
	return w.data();
}

} // namespace

int main(int argc, char **argv)
{
	/* Qt's graphics devices and its threaded drawing, as on Windows: the
	 * software drawing has no device to keep */
	qunsetenv("QT_QUICK_BACKEND");
	qputenv("QSG_RENDER_LOOP", "threaded");
	QGuiApplication app(argc, argv);
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	chimera::qt::PopupGraphics popupGraphics;
	app.installEventFilter(&popupGraphics);
	QQmlApplicationEngine engine;
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(window));
	if (!QTest::qWaitFor([&] { return window->rhi() != nullptr; }, 3000))
	{
		std::printf("SKIP: Qt drew without a graphics device here\n");
		return 77;
	}

	/* every menu, then the tooltip over a row of the Config menu */
	QList<QObject *> menus;
	for (const char *name : {"m0", "m1", "m2", "m3", "m4", "m5"})
		if (auto *menu = window->property(name).value<QObject *>()) menus.push_back(menu);
	CHECK(menus.size() == 6);
	/* Qt may throw a popup's window away and make another: a window gone holds nothing */
	std::vector<QPointer<QQuickWindow>> popups;
	for (QObject *menu : menus)
		if (QQuickWindow *w = openAndClose(menu, window)) popups.push_back(QPointer<QQuickWindow>(w));
	QObject *config = menus.value(3);
	auto *tip = window->property("tip").value<QObject *>();
	CHECK(config != nullptr && tip != nullptr);
	if (config != nullptr && tip != nullptr)
	{
		QMetaObject::invokeMethod(config, "open");
		CHECK(QTest::qWaitFor([&] { return config->property("opened").toBool(); }, 3000));
		const QPointer<QQuickWindow> w = openAndClose(tip, window);
		CHECK(!w.isNull() && w->type() == Qt::ToolTip);
		if (!w.isNull()) popups.push_back(w);
		const QPointer<QQuickWindow> configWindow = ownWindow(config);
		QMetaObject::invokeMethod(config, "close");
		CHECK(QTest::qWaitFor([&] { return configWindow.isNull() || !configWindow->isVisible(); }, 3000));
		QTest::qWait(50);
	}
	CHECK(popups.size() == 7);

	/* each one hidden, and none keeps a device */
	int kept = 0, gone = 0;
	for (const QPointer<QQuickWindow> &w : popups)
	{
		if (w.isNull())
		{
			gone++;
			continue;
		}
		CHECK(!w->isVisible());
		if (w->rhi() != nullptr) kept++;
	}
	std::printf("popup windows: %zu, gone since: %d, holding a graphics device while hidden: %d\n", popups.size(), gone, kept);
	CHECK(kept == 0);
	/* the main window keeps its own */
	CHECK(window->rhi() != nullptr);

	/* a menu opened again draws, in a window made anew or kept, and lets go again */
	for (int round = 0; round < 3; round++)
	{
		const QPointer<QQuickWindow> w = openAndClose(menus.value(0), window);
		CHECK(!w.isNull() && w->rhi() == nullptr);
	}

	/* changing theme updates already-created popup and tooltip window clear
	 * colours both while hidden and when shown again, preventing a stale-theme
	 * flicker on reopen (issue 851) */
	chimera::qt::applyTheme(
		QStringLiteral(R"({"WindowBackground": "#2B2B2B", "WindowText": "#E0E0E0", "InputBackground": "#1E1E1E", "MenuBackground": "#252526"})"),
		true);
	QCoreApplication::processEvents();
	const QPointer<QQuickWindow> darkMenuWin = openAndClose(menus.value(0), window);
	CHECK(!darkMenuWin.isNull() && darkMenuWin->color() == QColor(0x1E, 0x1E, 0x1E));
	QPointer<QQuickWindow> darkTipWin;
	if (config != nullptr && tip != nullptr)
	{
		QMetaObject::invokeMethod(config, "open");
		CHECK(QTest::qWaitFor([&] { return config->property("opened").toBool(); }, 3000));
		darkTipWin = openAndClose(tip, window);
		CHECK(!darkTipWin.isNull() && darkTipWin->color() == QColor(0x25, 0x25, 0x26));
		QMetaObject::invokeMethod(config, "close");
		const QPointer<QQuickWindow> cw = ownWindow(config);
		CHECK(QTest::qWaitFor([&] { return cw.isNull() || !cw->isVisible(); }, 3000));
		QTest::qWait(50);
	}

	chimera::qt::applyTheme(
		QStringLiteral(R"({"WindowBackground": "#F0F0F0", "WindowText": "#000000", "InputBackground": "#FFFFFF", "MenuBackground": "#F5F5F5"})"),
		false);
	QCoreApplication::processEvents();
	if (!darkMenuWin.isNull()) CHECK(darkMenuWin->color() == QColor(0xFF, 0xFF, 0xFF));
	if (!darkTipWin.isNull()) CHECK(darkTipWin->color() == QColor(0xF5, 0xF5, 0xF5));
	const QPointer<QQuickWindow> lightMenuWin = openAndClose(menus.value(0), window);
	CHECK(!lightMenuWin.isNull() && lightMenuWin->color() == QColor(0xFF, 0xFF, 0xFF));
	if (config != nullptr && tip != nullptr)
	{
		QMetaObject::invokeMethod(config, "open");
		CHECK(QTest::qWaitFor([&] { return config->property("opened").toBool(); }, 3000));
		const QPointer<QQuickWindow> lightTipWin = openAndClose(tip, window);
		CHECK(!lightTipWin.isNull() && lightTipWin->color() == QColor(0xF5, 0xF5, 0xF5));
		QMetaObject::invokeMethod(config, "close");
		const QPointer<QQuickWindow> cw = ownWindow(config);
		CHECK(QTest::qWaitFor([&] { return cw.isNull() || !cw->isVisible(); }, 3000));
		QTest::qWait(50);
	}

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
