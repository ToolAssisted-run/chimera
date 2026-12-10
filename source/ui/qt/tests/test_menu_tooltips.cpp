/* A tooltip over a menu's row shows whole, outside the row (issue 756). A
 * menu is a window of its own (issue 593), and a tooltip drawn inside that
 * window was kept within it by Qt: over File > Recent Projects with one
 * project it covered the row and was cut off at the top and bottom. The
 * window here has the main window's Recent Projects submenu, with a long path
 * and its tooltip as Main.qml has them, and a menu of its own with a tooltip
 * on each row, as a binding box's arrow opens (BindingBox.qml). Each row is
 * pointed at as a person does, in Chimera's style, and the tooltip must be a
 * window of its own, opaque (issue 687), clear of the row and of its full
 * size, and close when the pointer leaves the row. A tooltip in the window
 * itself stays drawn inside the window, as before. It runs on an X server
 * (x-server-run.py), where windows are placed as on a desktop.
 *
 * A row clicked while its tooltip shows closes the menus, and the tooltip's
 * window goes with them (issue 791): it stayed on the screen, an empty grey
 * box, until another tooltip showed. Both ways a project opens from the
 * menu are tried: the list of recent projects left as it was, and the list
 * made again with the project at its top, which takes away the row the
 * tooltip was for, as opening a project does. The row taken away while its
 * tooltip shows, the menu open, takes the tooltip's window away too.
 *
 * A recent project's row shows its tooltip only when the menu cuts its path
 * short (issue 791, decided 2026-12-10): a path shown whole shows none, and
 * a path too long for the menu shows whole in its tooltip. The test finds
 * that rule's line in Main.qml, so the menu here and Main.qml's agree. */
#include <QFile>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScreen>
#include <QTest>

#include <cstdio>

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
import QtQuick.Window
import "qrc:/chimera"
ApplicationWindow {
    width: 700; height: 400; visible: true
    property alias fileMenu: fileMenu
    property alias recentMenu: recentMenu
    property alias pickMenu: pickMenu
    // two paths too long for the menu, which is at most 70% of the screen
    // wide, and one it shows whole
    property var recent: ["D:\\Games\\Emulators\\TAS\\Movies\\J2ME\\Bookworm\\Bookworm (PopCap) (1.0.0) (CLDC-1.0, MIDP-1.0)\\Attempts\\Second attempt, the faster word list\\Bookworm (PopCap) (1.0.0) (CLDC-1.0, MIDP-1.0).chimeraProject",
                          "D:\\Games\\Emulators\\TAS\\Movies\\Xbox\\Soulcalibur II (USA) (Disc 1)\\Arcade mode, Nightmare, any difficulty, every stage\\Attempts\\Third attempt, with the new menu route and faster throws\\Soulcalibur II (USA).chimeraProject",
                          "D:\\TAS\\Pong.chimeraProject"]
    // the projects opened from the menu; whether opening one makes the rows again
    property var opened: []
    property bool remake: false
    function openPickMenu() { pickMenu.popup(40, 60) }
    // the tooltip every item shares
    readonly property ToolTip tip: plain.ToolTip.toolTip
    menuBar: MenuBar {
        delegate: MenuBarItem { objectName: "bar:" + text }
        Menu {
            id: fileMenu
            title: "File"
            delegate: MenuEntry {}
            Action { text: "New Chimera Project..." }
            Action { text: "Open Project..." }
            // as Main.qml's: the path is the row's text, and its tooltip when
            // the menu cuts it short (the line the test finds in Main.qml); a
            // project opened is put at the top, and the rows are made again,
            // once the menu has closed
            Menu {
                id: recentMenu
                title: "Recent Projects"
                property real widest: 0
                width: Math.min(Math.max(200, recentMenu.widest), Math.max(400, Screen.desktopAvailableWidth * 0.7))
                function fitWidth() {
                    let w = 0
                    for (let i = 0; i < recentMenu.count; i++) {
                        const item = recentMenu.itemAt(i)
                        if (item) w = Math.max(w, item.implicitWidth)
                    }
                    recentMenu.widest = w + recentMenu.leftPadding + recentMenu.rightPadding
                }
                Instantiator {
                    model: recent
                    delegate: MenuItem {
                        required property string modelData
                        objectName: modelData.indexOf("Bookworm") >= 0 ? "recentRow" : modelData.indexOf("Pong") >= 0 ? "shortRow" : "otherRow"
                        text: modelData
                        onTriggered: { opened = opened.concat([modelData]); if (remake) Qt.callLater(() => recent = [modelData].concat(recent.filter((p) => p !== modelData))) }
                        ToolTip.visible: hovered && implicitWidth > width + 0.5
                        ToolTip.delay: 500
                        ToolTip.text: modelData
                    }
                    onObjectAdded: (index, object) => { recentMenu.insertItem(index, object); Qt.callLater(recentMenu.fitWidth) }
                    onObjectRemoved: (index, object) => { recentMenu.removeItem(object); Qt.callLater(recentMenu.fitWidth) }
                }
            }
            Action { text: "Save Project" }
            Action { text: "Close Project" }
        }
    }
    // as BindingBox.qml's arrow opens: a menu of its own, a tooltip on each row
    Menu {
        id: pickMenu
        MenuItem { objectName: "pick0"; text: "Escape"; ToolTip.visible: hovered; ToolTip.text: "Binds the Escape key" }
        MenuItem { objectName: "pick1"; text: "WMouse L"; ToolTip.visible: hovered; ToolTip.text: "Binds the left mouse button" }
        MenuItem { objectName: "pick2"; text: "WMouse 1"; ToolTip.visible: hovered; ToolTip.text: "Binds the mouse auxiliary button 1" }
    }
    // a tooltip in the window itself
    Button {
        id: plain
        objectName: "plain"
        x: 300; y: 250
        text: "Plain"
        ToolTip.visible: hovered
        ToolTip.text: "A tooltip in the window"
    }
}
)QML";

QPoint middle(QQuickItem *item)
{
	return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
}

QRect onScreen(QQuickItem *item)
{
	return QRectF(item->mapToGlobal(QPointF(0, 0)), item->size()).toAlignedRect();
}

/* the tooltip windows on the screen */
int shownTipWindows()
{
	int n = 0;
	for (QWindow *w : QGuiApplication::allWindows())
		if ((w->flags() & Qt::WindowType_Mask) == Qt::ToolTip && w->isVisible()) n++;
	return n;
}

/* the row of the menu with this object name */
QQuickItem *row(QObject *menu, const QString &name)
{
	const int count = menu->property("count").toInt();
	for (int i = 0; i < count; i++)
	{
		QQuickItem *item = nullptr;
		QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
		if (item != nullptr && item->objectName() == name) return item;
	}
	return nullptr;
}

/* the pointer rests on a menu's row: its tooltip opens a window of its own,
 * opaque, clear of the row, its text whole and on the screen */
void tipOverRow(QObject *tip, QQuickItem *where, const char *text)
{
	std::printf("%s\n", text);
	QQuickWindow *menuWindow = where->window();
	CHECK(menuWindow != nullptr);
	if (menuWindow == nullptr) return;
	QTest::mouseMove(menuWindow, middle(where));
	CHECK(QTest::qWaitFor([&] { return tip->property("opened").toBool() && tip->property("text").toString() == QLatin1String(text); }, 3000));
	auto *box = qobject_cast<QQuickItem *>(tip->property("contentItem").value<QObject *>());
	CHECK(box != nullptr);
	if (box == nullptr) return;
	QQuickWindow *tipWindow = box->window();
	CHECK(tipWindow != nullptr);
	if (tipWindow == nullptr) return;
	const QRect rowRect = onScreen(where), tipRect = onScreen(box->parentItem() != nullptr ? box->parentItem() : box);
	const double width = tip->property("width").toDouble(), height = tip->property("height").toDouble();
	const double implicitWidth = tip->property("implicitWidth").toDouble(), implicitHeight = tip->property("implicitHeight").toDouble();
	std::printf("  row %d,%d %dx%d in menu window %d,%d %dx%d; tooltip %d,%d %dx%d (%.1fx%.1f, wants %.1fx%.1f), %s window\n",
	            rowRect.x(), rowRect.y(), rowRect.width(), rowRect.height(), menuWindow->x(), menuWindow->y(), menuWindow->width(),
	            menuWindow->height(), tipRect.x(), tipRect.y(), tipRect.width(), tipRect.height(), width, height, implicitWidth,
	            implicitHeight, tipWindow == menuWindow ? "the menu's" : "its own");
	/* a window of its own, a tooltip's, opaque as a menu's (issue 687), on the screen */
	CHECK(tipWindow != menuWindow);
	CHECK(tipWindow->isVisible());
	CHECK((tipWindow->flags() & Qt::WindowType_Mask) == Qt::ToolTip);
	std::printf("  tooltip window: colour alpha %d, alpha channel asked %d\n", tipWindow->color().alpha(),
	            tipWindow->requestedFormat().alphaBufferSize());
	CHECK(tipWindow->color().alpha() == 255);
	CHECK(tipWindow->requestedFormat().alphaBufferSize() <= 0);
	/* clear of the row it is about */
	CHECK(!tipRect.intersects(rowRect));
	/* its full size, its text on one line and not cut off, all on the screen */
	CHECK(width >= implicitWidth - 0.5 && height >= implicitHeight - 0.5);
	CHECK(box->height() >= box->implicitHeight() - 0.5);
	CHECK(box->property("lineCount").toInt() == 1);
	CHECK(tipWindow->width() >= width - 0.5 && tipWindow->height() >= height - 0.5);
	const QRect screen = tipWindow->screen() != nullptr ? tipWindow->screen()->availableGeometry() : QRect();
	CHECK(screen.contains(tipWindow->geometry()));
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	/* the recent projects' tooltip rule here is Main.qml's */
	{
		QFile main(QStringLiteral(":/chimera/Main.qml"));
		CHECK(main.open(QIODevice::ReadOnly));
		const QByteArray qml = main.readAll();
		const QByteArray line = "ToolTip.visible: hovered && implicitWidth > width + 0.5";
		CHECK(qml.contains(line) && QByteArray(kWindow).contains(line));
	}
	QQmlApplicationEngine engine;
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	window->requestActivate();
	CHECK(QTest::qWaitForWindowActive(window));
	QObject *fileMenu = window->property("fileMenu").value<QObject *>();
	QObject *recentMenu = window->property("recentMenu").value<QObject *>();
	QObject *pickMenu = window->property("pickMenu").value<QObject *>();
	QObject *tip = window->property("tip").value<QObject *>();
	auto *barItem = window->findChild<QQuickItem *>(QStringLiteral("bar:File"));
	auto *plain = window->findChild<QQuickItem *>(QStringLiteral("plain"));
	CHECK(fileMenu != nullptr && recentMenu != nullptr && pickMenu != nullptr && tip != nullptr && barItem != nullptr && plain != nullptr);
	if (fileMenu == nullptr || recentMenu == nullptr || pickMenu == nullptr || tip == nullptr || barItem == nullptr || plain == nullptr) return 1;

	/* File, then Recent Projects, opened by the pointer as a person does */
	QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, middle(barItem));
	CHECK(QTest::qWaitFor([&] { return fileMenu->property("opened").toBool(); }, 2000));
	QQuickItem *recentEntry = nullptr;
	for (int i = 0; i < fileMenu->property("count").toInt() && recentEntry == nullptr; i++)
	{
		QQuickItem *item = nullptr;
		QMetaObject::invokeMethod(fileMenu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
		if (item != nullptr && item->property("text").toString() == QLatin1String("Recent Projects")) recentEntry = item;
	}
	CHECK(recentEntry != nullptr && recentEntry->window() != nullptr);
	if (recentEntry == nullptr || recentEntry->window() == nullptr) return 1;
	QTest::mouseMove(recentEntry->window(), middle(recentEntry));
	QTest::mouseClick(recentEntry->window(), Qt::LeftButton, Qt::NoModifier, middle(recentEntry));
	CHECK(QTest::qWaitFor([&] { return recentMenu->property("opened").toBool(); }, 2000));
	QQuickItem *recent = row(recentMenu, QStringLiteral("recentRow"));
	QQuickItem *shortRow = row(recentMenu, QStringLiteral("shortRow"));
	CHECK(recent != nullptr && shortRow != nullptr);
	if (recent != nullptr && shortRow != nullptr)
	{
		/* the menu as wide as it may be, 70% of the screen: the long path cut
		 * short, the short one whole (issue 791, decided 2026-12-10) */
		CHECK(QTest::qWaitFor([&] { return recentMenu->property("widest").toDouble() > 0; }, 2000));
		std::printf("Recent Projects %.0f wide on a screen %d wide; long row wants %.0f of %.0f, short row %.0f of %.0f\n",
		            recentMenu->property("width").toDouble(), window->screen()->availableGeometry().width(), recent->implicitWidth(),
		            recent->width(), shortRow->implicitWidth(), shortRow->width());
		CHECK(recent->implicitWidth() > recent->width() + 0.5);
		CHECK(shortRow->implicitWidth() <= shortRow->width() + 0.5);
		/* a path shown whole has no tooltip: the pointer rests on it well past
		 * the tooltip's delay */
		std::printf("The short path, shown whole\n");
		QTest::mouseMove(shortRow->window(), middle(shortRow));
		QTest::qWait(1500);
		std::printf("  tooltip %s, %d tooltip window(s) on the screen\n", tip->property("visible").toBool() ? "open" : "closed", shownTipWindows());
		CHECK(!tip->property("visible").toBool());
		CHECK(shownTipWindows() == 0);
		/* a path cut short shows whole in its tooltip */
		const QByteArray longPath = recent->property("text").toString().toLatin1();
		tipOverRow(tip, recent, longPath.constData());
		/* from it to the short path: the tooltip closes, and its window goes */
		QTest::mouseMove(shortRow->window(), middle(shortRow));
		CHECK(QTest::qWaitFor([&] { return !tip->property("visible").toBool() && shownTipWindows() == 0; }, 2000));
		QTest::qWait(1000);
		CHECK(!tip->property("visible").toBool());
		CHECK(shownTipWindows() == 0);
		/* back to it, then to the File menu: the tooltip closes, the menus stay */
		QTest::mouseMove(recent->window(), middle(recent));
		CHECK(QTest::qWaitFor([&] { return tip->property("opened").toBool() && tip->property("text").toString() == QLatin1String(longPath); }, 3000));
		QTest::mouseMove(recentEntry->window(), middle(recentEntry));
		CHECK(QTest::qWaitFor([&] { return !tip->property("visible").toBool(); }, 2000));
		CHECK(fileMenu->property("opened").toBool());
	}
	QMetaObject::invokeMethod(fileMenu, "close");
	CHECK(QTest::qWaitFor([&] { return !fileMenu->property("visible").toBool() && !recentMenu->property("visible").toBool(); }, 2000));

	/* A project opened from File > Recent Projects while its row's tooltip
	 * shows: the menus close, and no tooltip window is left on the screen
	 * (issue 791). First with the list left as it is, then with the list made
	 * again, the project put at its top, which takes away the tooltip's row */
	for (const bool remake : {false, true})
	{
		std::printf("A recent project opened while its tooltip shows, the rows %s\n", remake ? "made again" : "left as they were");
		window->setProperty("remake", remake);
		const int openedBefore = window->property("opened").toList().size();
		QTest::mouseMove(window, QPoint(600, 350));
		QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, middle(barItem));
		CHECK(QTest::qWaitFor([&] { return fileMenu->property("opened").toBool(); }, 2000));
		QTest::mouseMove(recentEntry->window(), middle(recentEntry));
		QTest::mouseClick(recentEntry->window(), Qt::LeftButton, Qt::NoModifier, middle(recentEntry));
		CHECK(QTest::qWaitFor([&] { return recentMenu->property("opened").toBool(); }, 2000));
		QQuickItem *project = row(recentMenu, QStringLiteral("otherRow"));
		CHECK(project != nullptr && project->window() != nullptr);
		if (project == nullptr || project->window() == nullptr) break;
		const QString path = project->property("text").toString();
		QTest::mouseMove(project->window(), middle(project));
		CHECK(QTest::qWaitFor([&] { return tip->property("opened").toBool() && tip->property("text").toString() == path; }, 3000));
		std::printf("  tooltip shown: %d tooltip window(s) on the screen\n", shownTipWindows());
		CHECK(shownTipWindows() == 1);
		QTest::mouseClick(project->window(), Qt::LeftButton, Qt::NoModifier, middle(project));
		CHECK(QTest::qWaitFor([&] { return window->property("opened").toList().size() == openedBefore + 1; }, 2000));
		CHECK(QTest::qWaitFor([&] { return !fileMenu->property("visible").toBool() && !recentMenu->property("visible").toBool(); }, 2000));
		/* the tooltip closed, and its window with it; given time to linger */
		CHECK(QTest::qWaitFor([&] { return !tip->property("visible").toBool() && shownTipWindows() == 0; }, 2000));
		QTest::qWait(300);
		std::printf("  project opened: tooltip %s, %d tooltip window(s) on the screen\n",
		            tip->property("visible").toBool() ? "open" : "closed", shownTipWindows());
		CHECK(!tip->property("visible").toBool());
		CHECK(shownTipWindows() == 0);
	}

	/* the row taken away while its tooltip shows, the menus left open: the
	 * tooltip closes, and its window goes (issue 791) */
	{
		std::printf("A recent project's row taken away while its tooltip shows\n");
		QTest::mouseMove(window, QPoint(600, 350));
		QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, middle(barItem));
		CHECK(QTest::qWaitFor([&] { return fileMenu->property("opened").toBool(); }, 2000));
		QTest::mouseMove(recentEntry->window(), middle(recentEntry));
		QTest::mouseClick(recentEntry->window(), Qt::LeftButton, Qt::NoModifier, middle(recentEntry));
		CHECK(QTest::qWaitFor([&] { return recentMenu->property("opened").toBool(); }, 2000));
		QQuickItem *project = row(recentMenu, QStringLiteral("otherRow"));
		CHECK(project != nullptr && project->window() != nullptr);
		if (project != nullptr && project->window() != nullptr)
		{
			const QString path = project->property("text").toString();
			QTest::mouseMove(project->window(), middle(project));
			CHECK(QTest::qWaitFor([&] { return tip->property("opened").toBool() && tip->property("text").toString() == path; }, 3000));
			CHECK(shownTipWindows() == 1);
			QVariantList kept;
			for (const QVariant &p : window->property("recent").toList())
				if (p.toString() != path) kept.append(p);
			window->setProperty("recent", kept);
			CHECK(QTest::qWaitFor([&] { return !tip->property("visible").toBool() && shownTipWindows() == 0; }, 2000));
			QTest::qWait(300);
			std::printf("  row taken away: tooltip %s, %d tooltip window(s) on the screen, %d row(s) left\n",
			            tip->property("visible").toBool() ? "open" : "closed", shownTipWindows(), recentMenu->property("count").toInt());
			CHECK(!tip->property("visible").toBool());
			CHECK(shownTipWindows() == 0);
		}
		QMetaObject::invokeMethod(fileMenu, "close");
		CHECK(QTest::qWaitFor([&] { return !fileMenu->property("visible").toBool() && !recentMenu->property("visible").toBool(); }, 2000));
	}

	/* a menu of its own, a tooltip on every row */
	QMetaObject::invokeMethod(window, "openPickMenu");
	CHECK(QTest::qWaitFor([&] { return pickMenu->property("opened").toBool(); }, 2000));
	const struct { const char *name, *text; } picks[] = {
		{"pick0", "Binds the Escape key"},
		{"pick1", "Binds the left mouse button"},
		{"pick2", "Binds the mouse auxiliary button 1"},
	};
	for (const auto &p : picks)
	{
		QQuickItem *r = row(pickMenu, QString::fromLatin1(p.name));
		CHECK(r != nullptr);
		if (r != nullptr) tipOverRow(tip, r, p.text);
	}
	/* the pointer leaves the menu: the tooltip closes; a click in the window
	 * outside the menu still closes the menu */
	QTest::mouseMove(window, QPoint(600, 350));
	CHECK(QTest::qWaitFor([&] { return !tip->property("visible").toBool(); }, 2000));
	CHECK(pickMenu->property("opened").toBool());
	QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, QPoint(600, 350));
	CHECK(QTest::qWaitFor([&] { return !pickMenu->property("visible").toBool(); }, 2000));

	/* a tooltip in the window itself is drawn inside it, as before */
	std::printf("A tooltip in the window\n");
	QTest::mouseMove(window, middle(plain));
	CHECK(QTest::qWaitFor([&] { return tip->property("opened").toBool() && tip->property("text").toString() == QLatin1String("A tooltip in the window"); }, 3000));
	auto *box = qobject_cast<QQuickItem *>(tip->property("contentItem").value<QObject *>());
	CHECK(box != nullptr && box->window() == window);
	QTest::mouseMove(window, QPoint(600, 350));
	CHECK(QTest::qWaitFor([&] { return !tip->property("visible").toBool(); }, 2000));

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
