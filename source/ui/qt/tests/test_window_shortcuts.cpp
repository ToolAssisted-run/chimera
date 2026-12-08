/* A key combination goes to the shortcut of the window that has the
 * keyboard, or, when that window has none on it, to the main window's
 * (issue 754). Before, the main window and every open tool window counted
 * as active together (the tool windows are the main window's), so Ctrl+S
 * pressed in TAStudio matched the main window's Save Project, the Lua
 * Console's Save Session and RAM Watch's Save, and Qt took them in turn,
 * one a press: the first Ctrl+S opened the Lua Console's Save Session As.
 *
 * The windows here have the shape of the program's: the main window, and
 * inside it TAStudio, the Lua Console, RAM Search, RAM Watch and the Hex
 * Editor, each owned by the main window, with the shortcuts those windows
 * have on the keys more than one of them uses (the menus' Actions as each
 * window declares them). Each window is brought to the front, a combination
 * pressed, and what it did is checked: the first press, then a second, as
 * Qt went to the next match at each press.
 * It runs on an X server (x-server-run.py): Qt's offscreen platform may not
 * move the keyboard between windows as a desktop does. */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <cstdio>

#include "../shortcut_owners.hpp"

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

const char *const kWindows = R"QML(
import QtQuick
import QtQuick.Controls
import "qrc:/chimera"
ApplicationWindow {
    id: main
    objectName: "main"
    x: 0; y: 0; width: 300; height: 200; visible: true
    // what each shortcut did, in order
    property var ran: []
    function did(what) { main.ran = main.ran.concat([what]) }
    property alias saveProject: saveProject
    property alias saveSession: saveSession
    menuBar: MenuBar {
        Menu {
            title: "File"
            delegate: ShortcutMenuEntry {}
            Action { id: saveProject; text: "Save Project"; shortcut: "Ctrl+S"; onTriggered: main.did("save project") }
            Action { text: "Save Project As..."; shortcut: "Ctrl+Shift+S"; onTriggered: main.did("save project as") }
        }
    }
    ApplicationWindow {
        objectName: "tastudio"
        transientParent: main
        x: 320; y: 0; width: 300; height: 200; visible: true
        menuBar: MenuBar {
            Menu {
                title: "Edit"
                Action { text: "Copy"; shortcut: StandardKey.Copy; onTriggered: main.did("tastudio copy") }
                Action { text: "Paste"; shortcut: StandardKey.Paste; onTriggered: main.did("tastudio paste") }
            }
        }
    }
    ApplicationWindow {
        objectName: "luaConsole"
        transientParent: main
        x: 640; y: 0; width: 300; height: 200; visible: true
        Action { text: "New Script"; shortcut: "Ctrl+N"; onTriggered: main.did("lua new script") }
        Action { text: "Open Script..."; shortcut: "Ctrl+O"; onTriggered: main.did("lua open script") }
        Action { text: "Edit Script"; shortcut: "Ctrl+E"; onTriggered: main.did("lua edit script") }
        menuBar: MenuBar {
            Menu {
                title: "File"
                delegate: ShortcutMenuEntry {}
                Action { id: saveSession; text: "Save Session"; shortcut: "Ctrl+S"; onTriggered: main.did("lua save session") }
                Action { text: "Save Session As..."; shortcut: "Ctrl+Shift+S"; onTriggered: main.did("lua save session as") }
            }
        }
    }
    ApplicationWindow {
        objectName: "ramSearch"
        transientParent: main
        x: 0; y: 240; width: 300; height: 200; visible: true
        Action { text: "Freeze Address"; shortcut: "Ctrl+F"; onTriggered: main.did("ram search freeze") }
        Action { text: "Undo"; shortcut: "Ctrl+Z"; onTriggered: main.did("ram search undo") }
        menuBar: MenuBar {
            Menu {
                title: "File"
                delegate: ShortcutMenuEntry {}
                Action { text: "Open..."; shortcut: "Ctrl+O"; onTriggered: main.did("ram search open") }
                // greyed while no file is open, as RAM Search's is
                Action { text: "Save"; shortcut: "Ctrl+S"; enabled: false; onTriggered: main.did("ram search save") }
            }
        }
    }
    ApplicationWindow {
        objectName: "ramWatch"
        transientParent: main
        x: 320; y: 240; width: 300; height: 200; visible: true
        Action { text: "New List"; shortcut: "Ctrl+N"; onTriggered: main.did("ram watch new list") }
        Action { text: "Open..."; shortcut: "Ctrl+O"; onTriggered: main.did("ram watch open") }
        Action { text: "Save"; shortcut: "Ctrl+S"; onTriggered: main.did("ram watch save") }
        Action { text: "Freeze Address"; shortcut: "Ctrl+F"; onTriggered: main.did("ram watch freeze") }
        Action { text: "Undo"; shortcut: "Ctrl+Z"; onTriggered: main.did("ram watch undo") }
        Shortcut { sequences: ["Ctrl+Shift+Z"]; onActivated: main.did("ram watch redo") }
        // the watch list, which copies its rows on Ctrl+C itself
        Item {
            anchors.fill: parent
            focus: true
            Keys.onPressed: (event) => { if (event.matches(StandardKey.Copy)) { main.did("ram watch copy"); event.accepted = true } }
        }
    }
    // the Hex Editor, shown later, while TAStudio has the keyboard
    ApplicationWindow {
        objectName: "hexEditor"
        transientParent: main
        x: 640; y: 240; width: 300; height: 200; visible: false
        Action { text: "Copy"; shortcut: "Ctrl+C"; onTriggered: main.did("hex copy") }
        Action { text: "Find..."; shortcut: "Ctrl+F"; onTriggered: main.did("hex find") }
        Action { text: "Edit Export"; shortcut: "Ctrl+E"; onTriggered: main.did("hex export") }
        menuBar: MenuBar {
            Menu {
                title: "File"
                delegate: ShortcutMenuEntry {}
                Action { text: "Save as binary..."; shortcut: "Ctrl+Shift+S"; onTriggered: main.did("hex save as binary") }
            }
        }
    }
}
)QML";

QQuickWindow *root = nullptr;

QQuickWindow *window(const char *name)
{
	if (QLatin1String(name) == QLatin1String("main")) return root;
	return root->findChild<QQuickWindow *>(QLatin1String(name));
}

bool bringToFront(QQuickWindow *w)
{
	w->requestActivate();
	return QTest::qWaitFor([w] { return QGuiApplication::focusWindow() == w; }, 3000);
}

/* what the combination did, pressed once in the window that has the
 * keyboard, then what a second press did: Qt took shortcuts that matched
 * together in turn, one a press, so each press is checked */
struct Pressed
{
	QString first, second;
};
Pressed press(int key, Qt::KeyboardModifiers mods)
{
	Pressed out;
	for (QString *did : {&out.first, &out.second})
	{
		root->setProperty("ran", QVariantList());
		QTest::keyClick(QGuiApplication::focusWindow(), static_cast<Qt::Key>(key), mods);
		QTest::qWait(50);
		*did = root->property("ran").toStringList().join(QLatin1String(", "));
	}
	return out;
}

struct Case
{
	const char *window; /* the window brought to the front */
	int key;
	Qt::KeyboardModifiers mods;
	const char *keys;   /* as said */
	const char *did;    /* what the press did, "" for nothing */
};

constexpr Qt::KeyboardModifiers ctrl = Qt::ControlModifier, ctrlShift = Qt::ControlModifier | Qt::ShiftModifier;

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	/* as the program has it (main.cpp) */
	chimera::qt::ShortcutOwners owners;
	QQmlApplicationEngine engine;
	engine.loadData(kWindows);
	root = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(root != nullptr);
	if (root == nullptr) return 1;
	for (const char *name : {"main", "tastudio", "luaConsole", "ramSearch", "ramWatch", "hexEditor"}) CHECK(window(name) != nullptr);
	if (failures != 0) return 1;
	CHECK(QTest::qWaitForWindowExposed(root));

	const Case cases[] = {
		/* the issue: Ctrl+S in TAStudio saves the project, in the Lua Console its session */
		{"tastudio", Qt::Key_S, ctrl, "Ctrl+S", "save project"},
		{"luaConsole", Qt::Key_S, ctrl, "Ctrl+S", "lua save session"},
		{"tastudio", Qt::Key_S, ctrl, "Ctrl+S", "save project"},
		{"main", Qt::Key_S, ctrl, "Ctrl+S", "save project"},
		{"luaConsole", Qt::Key_S, ctrlShift, "Ctrl+Shift+S", "lua save session as"},
		{"tastudio", Qt::Key_S, ctrlShift, "Ctrl+Shift+S", "save project as"},
		{"ramWatch", Qt::Key_S, ctrl, "Ctrl+S", "ram watch save"},
		/* RAM Search's Save is greyed: Ctrl+S there is still its own, and does nothing */
		{"ramSearch", Qt::Key_S, ctrl, "Ctrl+S", ""},
		{"ramSearch", Qt::Key_S, ctrlShift, "Ctrl+Shift+S", "save project as"},
		/* the tool windows' own keys, each in its window and nowhere else */
		{"luaConsole", Qt::Key_O, ctrl, "Ctrl+O", "lua open script"},
		{"ramSearch", Qt::Key_O, ctrl, "Ctrl+O", "ram search open"},
		{"ramWatch", Qt::Key_O, ctrl, "Ctrl+O", "ram watch open"},
		{"tastudio", Qt::Key_O, ctrl, "Ctrl+O", ""},
		{"main", Qt::Key_O, ctrl, "Ctrl+O", ""},
		{"luaConsole", Qt::Key_N, ctrl, "Ctrl+N", "lua new script"},
		{"ramWatch", Qt::Key_N, ctrl, "Ctrl+N", "ram watch new list"},
		{"tastudio", Qt::Key_N, ctrl, "Ctrl+N", ""},
		{"ramSearch", Qt::Key_F, ctrl, "Ctrl+F", "ram search freeze"},
		{"ramWatch", Qt::Key_F, ctrl, "Ctrl+F", "ram watch freeze"},
		{"ramSearch", Qt::Key_Z, ctrl, "Ctrl+Z", "ram search undo"},
		{"ramWatch", Qt::Key_Z, ctrl, "Ctrl+Z", "ram watch undo"},
		{"ramWatch", Qt::Key_Z, ctrlShift, "Ctrl+Shift+Z", "ram watch redo"},
		{"ramSearch", Qt::Key_Z, ctrlShift, "Ctrl+Shift+Z", ""},
		{"luaConsole", Qt::Key_E, ctrl, "Ctrl+E", "lua edit script"},
		{"ramWatch", Qt::Key_E, ctrl, "Ctrl+E", ""},
		/* Ctrl+C is TAStudio's Copy in TAStudio, and the watch list's own in RAM Watch */
		{"tastudio", Qt::Key_C, ctrl, "Ctrl+C", "tastudio copy"},
		{"ramWatch", Qt::Key_C, ctrl, "Ctrl+C", "ram watch copy"},
		{"main", Qt::Key_C, ctrl, "Ctrl+C", ""},
		{"luaConsole", Qt::Key_V, ctrl, "Ctrl+V", ""},
	};
	for (const Case &c : cases)
	{
		QQuickWindow *w = window(c.window);
		CHECK(bringToFront(w));
		const Pressed did = press(c.key, c.mods);
		const bool first = did.first == QLatin1String(c.did), second = did.second == QLatin1String(c.did);
		std::printf("%-10s %-12s %-22s %-22s %s\n", c.window, c.keys, did.first.isEmpty() ? "(nothing)" : qPrintable(did.first),
		            did.second.isEmpty() ? "(nothing)" : qPrintable(did.second), first && second ? "ok" : "WRONG");
		if (!first || !second) std::fprintf(stderr, "  expected: %s\n", *c.did != 0 ? c.did : "(nothing)");
		CHECK(first);
		CHECK(second);
	}

	/* a window's menus still show its keys while it is in front */
	QObject *saveProject = root->property("saveProject").value<QObject *>(), *saveSession = root->property("saveSession").value<QObject *>();
	CHECK(bringToFront(window("luaConsole")));
	CHECK(saveSession->property("shortcut").toString() == QLatin1String("Ctrl+S"));
	CHECK(bringToFront(root));
	CHECK(saveProject->property("shortcut").toString() == QLatin1String("Ctrl+S"));

	/* a tool window shown while another has the keyboard: its keys are not
	 * the front window's (the Hex Editor has Ctrl+Shift+S, Ctrl+C, Ctrl+F) */
	QQuickWindow *hex = window("hexEditor");
	CHECK(bringToFront(window("tastudio")));
	hex->show();
	CHECK(QTest::qWaitForWindowExposed(hex));
	QTest::qWait(100);
	const bool stayed = QGuiApplication::focusWindow() == window("tastudio");
	std::printf("the Hex Editor shown; the keyboard %s\n", stayed ? "stayed on TAStudio" : "moved, and is given back to TAStudio");
	if (!stayed) CHECK(bringToFront(window("tastudio")));
	const Pressed saved = press(Qt::Key_S, ctrlShift), copied = press(Qt::Key_C, ctrl);
	std::printf("tastudio, the Hex Editor shown: Ctrl+Shift+S %s then %s, Ctrl+C %s then %s\n", qPrintable(saved.first),
	            qPrintable(saved.second), qPrintable(copied.first), qPrintable(copied.second));
	CHECK(saved.first == QLatin1String("save project as") && saved.second == saved.first);
	CHECK(copied.first == QLatin1String("tastudio copy") && copied.second == copied.first);
	CHECK(bringToFront(hex));
	const Pressed found = press(Qt::Key_F, ctrl), binary = press(Qt::Key_S, ctrlShift);
	std::printf("hexEditor: Ctrl+F %s then %s, Ctrl+Shift+S %s then %s\n", qPrintable(found.first), qPrintable(found.second),
	            qPrintable(binary.first), qPrintable(binary.second));
	CHECK(found.first == QLatin1String("hex find") && found.second == found.first);
	CHECK(binary.first == QLatin1String("hex save as binary") && binary.second == binary.first);

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
