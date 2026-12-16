/* The questions asked before the program quits (QuitQuestions.qml,
 * user-decided 2026-12-15): the project's first, then RAM Watch's, the Lua
 * Console's and Macro Input's own questions, each window shown for its
 * question, and then the program quits with every window. Cancel at any of
 * them stops the quit and leaves the changes; No goes on to the next; a save
 * that fails stops the quit and keeps the window and its changes, on the way
 * out and when the window itself is closed. A question closed with no button
 * (Escape) stops the quit too, and a save by hand later does not go on with
 * it. Once every question is answered, the windows close with the program
 * without asking again. The main window's close button asks the same, and
 * ends the program with a tool window floating on its own. A quit some
 * window refuses leaves every window asking again. Customize's box skips
 * them all.
 * The tool windows are the program's, over the view models the program
 * uses, with a game's movie for Macro Input's macros; the project's question
 * is played by the test. The quit is Qt's own: Qt.quit() reaches the
 * application's quit queued, as QQmlApplicationEngine has it, under the
 * application's event loop, which ends when the quit goes through. The
 * clicks and keys are real ones, through Qt's test module.
 *   test-quit-questions <work folder> <package> <game's project> */
#include <QPointer>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>
#include <QTimer>

#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>

#include "chimera/vm/input_log.hpp"
#include "chimera/vm/lua_bridge.hpp"
#include "chimera/vm/lua_console_vm.hpp"
#include "chimera/vm/macro_tool_vm.hpp"
#include "chimera/vm/piano_roll_vm.hpp"
#include "chimera/vm/ram_watch_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "../core_windows.hpp"
#include "../file_places.hpp"
#include "../portal_file_chooser.hpp"
#include "../qml_view_model.hpp"

namespace fs = std::filesystem;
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

/* Qt's quit as it reaches the application: counted, and let through */
class QuitSeen : public QObject
{
public:
	int quits = 0;
	bool eventFilter(QObject *, QEvent *e) override
	{
		if (e->type() == QEvent::Quit) quits++;
		return false;
	}
};

/* the main window as Main.qml has it for quitting, with the project's
 * question played by the test: asked when the project is unsaved, answered
 * No by answerProject(true) and Cancel by answerProject(false). A window
 * that refuses to close while it is busy, as Media Maker making a file does */
const char *const kWindow = R"(
import QtQuick
import QtQuick.Controls
import "qrc:/chimera"
ApplicationWindow {
    id: root
    visible: true
    width: 480; height: 320
    property bool projectUnsaved: false
    property int projectAsked: 0
    property var projectThen: null
    property bool neverAskSave: false
    property alias leaving: quit.leaving
    function quitProgram() { quit.ask() }
    function answerProject(no) { const then = root.projectThen; root.projectThen = null; if (no) then() }
    // the answer given with another Qt.callLater batch already waiting, as
    // the menu bar's menus queue one when the main window's active state changes
    function answerProjectWithBatchWaiting(no) { Qt.callLater(() => {}); root.answerProject(no) }
    function saveMacroByHand(zone) { macroToolWindow.saveZone(zone) }
    onClosing: (close) => quit.mainClosing(close)
    QuitQuestions {
        id: quit
        askProject: (then) => {
            if (!root.projectUnsaved || root.neverAskSave) { then(); return }
            root.projectAsked++
            root.projectThen = then
        }
        tools: [ramWatchWindow, luaConsoleWindow, macroToolWindow]
        skip: root.neverAskSave
    }
    Window {
        id: busyWindow
        objectName: "busyWindow"
        width: 200; height: 100
        property bool busy: false
        onClosing: (close) => { if (busyWindow.busy) close.accepted = false }
    }
    RamWatch { id: ramWatchWindow; vm: watches; visible: false; quitting: root.leaving }
    LuaConsole { id: luaConsoleWindow; vm: console; visible: false; quitting: root.leaving; width: 700; height: 400 }
    MacroTool {
        id: macroToolWindow; vm: macros; pianoRoll: roll; visible: false; quitting: root.leaving
        folderOf: (kind) => macroFolder
    }
}
)";

/* the button whose text is `text`, anywhere under `item` (the question is drawn inside its window) */
QQuickItem *buttonIn(QQuickItem *item, const QString &text)
{
	if (QString(item->metaObject()->className()).contains(QLatin1String("Button")) && item->property("text").toString().remove('&') == text &&
		item->isVisible())
		return item;
	for (QQuickItem *child : item->childItems())
		if (QQuickItem *found = buttonIn(child, text)) return found;
	return nullptr;
}

bool opened(QObject *dialog) { return dialog != nullptr && dialog->property("visible").toBool(); }

/* a button of the question open in `window` clicked */
bool click(QQuickWindow *window, const QString &text)
{
	/* a window just shown for its question takes clicks once it is on screen */
	if (!QTest::qWaitForWindowExposed(window)) return false;
	QTest::qWait(100);
	QQuickItem *b = buttonIn(window->contentItem(), text);
	if (b == nullptr) return false;
	const QPointF centre = b->mapToScene(QPointF(b->width() / 2, b->height() / 2));
	QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
	return true;
}

/* a save dialog, once open, closed with no answer and then finished with `file`,
 * working the same whether Chimera's own chooser or the system's dialog is shown */
bool answerSave(QObject *dialog, const fs::path &file)
{
	if (!QTest::qWaitFor([&] { return dialog->property("shown").toBool(); }, 3000)) return false;
	if (!dialog->property("usesSystem").toBool())
	{
		QObject *chooser = nullptr;
		if (!QTest::qWaitFor([&] {
			chooser = dialog->property("builtin").value<QObject *>();
			return chooser != nullptr && chooser->property("opened").toBool();
		}, 3000))
			return false;
	}
	QMetaObject::invokeMethod(dialog, "close");
	if (!QTest::qWaitFor([&] { return !dialog->property("shown").toBool(); }, 3000)) return false;
	if (QObject *chooser = dialog->property("builtin").value<QObject *>(); chooser != nullptr)
	{
		if (!QTest::qWaitFor([&] { return !chooser->property("visible").toBool(); }, 3000)) return false;
	}
	const QVariantList urls{QUrl::fromLocalFile(QString::fromStdString(file.string()))};
	QMetaObject::invokeMethod(dialog, "finish", Q_ARG(QVariant, QVariant(urls)));
	return true;
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	if (argc < 4)
	{
		std::fprintf(stderr, "usage: test-quit-questions <work folder> <package> <game's project>\n");
		return 2;
	}
	QQuickStyle::setStyle(QStringLiteral("Fusion"));
	const fs::path work = fs::absolute(argv[1]);
	const std::string package = fs::absolute(argv[2]).string();
	std::error_code ec;
	fs::remove_all(work, ec);
	fs::create_directories(work / "lists");
	fs::create_directories(work / "sessions");
	fs::create_directories(work / "game");
	/* the game's project, and the game beside it, copied: other tests open them too */
	const fs::path given = fs::absolute(argv[3]);
	const fs::path project = work / "game" / given.filename();
	for (const fs::directory_entry &e : fs::directory_iterator(given.parent_path()))
		if (e.path().stem() == given.stem() && e.is_regular_file()) fs::copy_file(e.path(), work / "game" / e.path().filename(), ec);

	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	session.cacheFolder.set((work / "cache").string());
	qt::CoreWindows coreWindows(session);
	vm::PianoRollViewModel roll(d, inputs, session);
	vm::MacroToolViewModel macros(d, roll, session);
	vm::RamWatchViewModel watches(d, session);
	vm::LuaBridge lua;
	vm::LuaConsoleViewModel console(d, lua);
	qt::QmlViewModel watchesQml(watches), consoleQml(console), macrosQml(macros), rollQml(roll);
	std::string error;

	/* a watch list and a Lua Console session, each saved to its file and changed since */
	const fs::path list = work / "lists" / "kept.wch", kept = work / "sessions" / "kept.luases";
	CHECK(watches.run("addSeparator", {std::string("saved")}, error).has_value());
	CHECK(watches.run("save", {list.string()}, error).has_value() && !watches.changed.get());
	CHECK(watches.run("addSeparator", {std::string("not saved")}, error).has_value() && watches.changed.get());
	CHECK(console.run("saveSessionAs", {kept.string()}, error).has_value() && !console.changes.get());
	CHECK(console.run("insertSeparator", {}, error).has_value() && console.changes.get());

	/* a game's movie of six frames, for Macro Input's macros */
	session.run("openProject", {project.string(), package}, error);
	CHECK(QTest::qWaitFor([&] { return session.isOpen.get(); }, 30000));
	if (!session.isOpen.get())
	{
		std::fprintf(stderr, "the game did not open: %s %s\n", error.c_str(), session.status.get().c_str());
		return 1;
	}
	session.recordingMode.set(true);
	auto advance = [&](int64_t n) {
		const int64_t to = session.frame.get() + n;
		for (int64_t i = 0; i < n; i++) session.run("frameAdvance", {}, error);
		return QTest::qWaitFor([&] { return session.frame.get() == to && roll.frameCount.get() >= to; }, 10000);
	};
	session.key("Down", true);
	CHECK(advance(3));
	session.key("Down", false);
	CHECK(advance(3));
	/* two macros of it, not saved */
	auto twoMacros = [&] {
		const size_t before = macros.zones().size();
		return macros.run("setZone", {int64_t{0}, int64_t{2}}, error).has_value() && macros.run("setZone", {int64_t{3}, int64_t{5}}, error).has_value() &&
		       macros.zones().size() == before + 2 && macros.unsavedCount.get() == 2;
	};
	/* the last two macros saved without asking */
	auto saveMacros = [&](const char *a, const char *b) {
		const int64_t last = static_cast<int64_t>(macros.zones().size()) - 1;
		return macros.run("saveAs", {last, (work / "macros" / a).string()}, error).has_value() &&
		       macros.run("saveAs", {last - 1, (work / "macros" / b).string()}, error).has_value() && macros.unsavedCount.get() == 0;
	};
	CHECK(twoMacros());
	const fs::path macroFolder = work / "macros";

	QQmlEngine engine;
	qt::PortalFileChooser portalChooser;
	qt::FilePlaces filePlaces;
	engine.rootContext()->setContextProperty(QStringLiteral("portalChooser"), &portalChooser);
	engine.rootContext()->setContextProperty(QStringLiteral("filePlaces"), &filePlaces);
	engine.rootContext()->setContextProperty(QStringLiteral("watches"), &watchesQml);
	engine.rootContext()->setContextProperty(QStringLiteral("console"), &consoleQml);
	engine.rootContext()->setContextProperty(QStringLiteral("macros"), &macrosQml);
	engine.rootContext()->setContextProperty(QStringLiteral("roll"), &rollQml);
	engine.rootContext()->setContextProperty(QStringLiteral("macroFolder"), QUrl::fromLocalFile(QString::fromStdString(macroFolder.string())));
	/* Qt's own quit, as QQmlApplicationEngine has Qt.quit() reach it: queued */
	QObject::connect(&engine, &QQmlEngine::quit, &app, &QCoreApplication::quit, Qt::QueuedConnection);
	QuitSeen seen;
	app.installEventFilter(&seen);
	QQmlComponent component(&engine);
	component.setData(kWindow, QUrl(QStringLiteral("qrc:/quit-questions-test.qml")));
	QObject *made = component.create();
	if (made == nullptr) std::fprintf(stderr, "%s\n", qPrintable(component.errorString()));
	auto *main = qobject_cast<QQuickWindow *>(made);
	CHECK(main != nullptr);
	if (main == nullptr) return 1;
	auto *ramWatch = main->findChild<QQuickWindow *>(QStringLiteral("ramWatchWindow"));
	auto *luaConsole = main->findChild<QQuickWindow *>(QStringLiteral("luaConsoleWindow"));
	auto *macroTool = main->findChild<QQuickWindow *>(QStringLiteral("macroToolWindow"));
	auto *busy = main->findChild<QQuickWindow *>(QStringLiteral("busyWindow"));
	CHECK(ramWatch != nullptr && luaConsole != nullptr && macroTool != nullptr && busy != nullptr);
	if (ramWatch == nullptr || luaConsole == nullptr || macroTool == nullptr || busy == nullptr) return 1;
	QObject *watchAsk = ramWatch->findChild<QObject *>(QStringLiteral("askSaveDialog"));
	QObject *sessionAsk = luaConsole->findChild<QObject *>(QStringLiteral("askSaveDialog"));
	QObject *macroAsk = macroTool->findChild<QObject *>(QStringLiteral("macroUnsavedDialog"));
	QObject *macroSave = macroTool->findChild<QObject *>(QStringLiteral("macroSaveDialog"));
	CHECK(watchAsk != nullptr && sessionAsk != nullptr && macroAsk != nullptr && macroSave != nullptr);
	if (watchAsk == nullptr || sessionAsk == nullptr || macroAsk == nullptr || macroSave == nullptr) return 1;
	auto leaving = [&] { return main->property("leaving").toBool(); };
	auto asked = [&] { return main->property("projectAsked").toInt(); };
	auto quitProgram = [&] { QMetaObject::invokeMethod(main, "quitProgram"); };
	auto answerProject = [&](bool no) { QMetaObject::invokeMethod(main, "answerProject", Q_ARG(QVariant, no)); };
	auto settle = [] { QTest::qWait(150); };
	QuitSeen *seenp = &seen;
	/* the quit went through: Qt closed every window it had (a window closed
	 * loses its handle; one that refused keeps it) */
	auto quitWent = [seenp] {
		if (seenp->quits == 0) return false;
		for (QWindow *w : QGuiApplication::topLevelWindows())
			if (w->handle() != nullptr) return false;
		return true;
	};

	/* one stretch of the program, under the application's event loop: true
	 * when the program quit (the loop ended by Qt's quit), false when it is
	 * still running once `steps` are done */
	constexpr int kStillRunning = 7;
	auto run = [&](const char *what, const std::function<void()> &steps) {
		seen.quits = 0;
		if (!main->isVisible()) main->show();
		QTimer::singleShot(0, &app, [&] {
			CHECK(QTest::qWaitForWindowExposed(main));
			settle();
			steps();
			settle();
			if (!quitWent()) app.exit(kStillRunning);
		});
		QTimer guard;
		guard.setSingleShot(true);
		QObject::connect(&guard, &QTimer::timeout, &app, [&] { std::fprintf(stderr, "%s: timed out\n", what); app.exit(99); });
		guard.start(60000);
		const int code = app.exec();
		guard.stop();
		CHECK(code == 0 || code == kStillRunning);
		std::printf("%s: %s\n", what, code == 0 ? "the program quit" : "the program still running");
		return code == 0;
	};

	/* the project first: nothing else is asked until it is answered, and Cancel there stops the quit */
	CHECK(!run("the project's question, then RAM Watch's, Cancel and failed saves", [&] {
		main->setProperty("projectUnsaved", true);
		quitProgram();
		settle();
		CHECK(asked() == 1 && !opened(watchAsk) && !ramWatch->isVisible() && seen.quits == 0);
		answerProject(false);
		settle();
		CHECK(seen.quits == 0 && !leaving() && !opened(watchAsk));

		/* No to the project: RAM Watch is shown with its question; Cancel there stops the quit, the list kept */
		quitProgram();
		settle();
		answerProject(true);
		CHECK(QTest::qWaitFor([&] { return ramWatch->isVisible() && opened(watchAsk); }, 3000));
		CHECK(!opened(sessionAsk) && !opened(macroAsk) && seen.quits == 0);
		CHECK(click(ramWatch, QStringLiteral("Cancel")));
		CHECK(QTest::qWaitFor([&] { return !opened(watchAsk); }, 3000));
		settle();
		CHECK(seen.quits == 0 && !leaving() && watches.changed.get() && watches.count.get() == 2 && !opened(sessionAsk));

		/* a save that fails stops the quit: Yes, the list's folder gone, keeps the window, the list and its changes */
		main->setProperty("projectUnsaved", false);
		fs::remove_all(work / "lists", ec);
		quitProgram();
		CHECK(QTest::qWaitFor([&] { return opened(watchAsk); }, 3000));
		CHECK(click(ramWatch, QStringLiteral("Yes")));
		CHECK(QTest::qWaitFor([&] { return !opened(watchAsk); }, 3000));
		settle();
		std::printf("Yes in RAM Watch, the save failed: %d quits, the window %s, the list %s, Lua Console asked: %s\n", seen.quits,
		            ramWatch->isVisible() ? "shown" : "hidden", watches.changed.get() ? "still changed" : "let go", opened(sessionAsk) ? "yes" : "no");
		CHECK(seen.quits == 0 && !leaving() && ramWatch->isVisible() && watches.changed.get() && watches.count.get() == 2 && !opened(sessionAsk));

		/* and so does closing the window itself: Yes with the save failing leaves it open, the changes kept */
		ramWatch->close();
		CHECK(QTest::qWaitFor([&] { return opened(watchAsk); }, 3000));
		CHECK(click(ramWatch, QStringLiteral("Yes")));
		CHECK(QTest::qWaitFor([&] { return !opened(watchAsk); }, 3000));
		settle();
		CHECK(ramWatch->isVisible() && watches.changed.get() && watches.count.get() == 2);

		/* the Lua Console's session the same, closing its window: the session's folder gone, Yes keeps the window and the changes */
		fs::remove_all(work / "sessions", ec);
		luaConsole->show();
		CHECK(QTest::qWaitForWindowExposed(luaConsole));
		luaConsole->close();
		CHECK(QTest::qWaitFor([&] { return opened(sessionAsk); }, 3000));
		CHECK(click(luaConsole, QStringLiteral("Yes")));
		CHECK(QTest::qWaitFor([&] { return !opened(sessionAsk); }, 3000));
		settle();
		std::printf("Lua Console closed, Yes, the save failed: the window %s, the session %s\n", luaConsole->isVisible() ? "shown" : "hidden",
		            console.changes.get() ? "still changed" : "let go");
		CHECK(luaConsole->isVisible() && console.changes.get());
		luaConsole->hide();
		ramWatch->hide();
	}));

	/* from here RAM Watch's list and the Lua Console's session are saved: Macro Input alone asks */
	fs::create_directories(work / "lists");
	fs::create_directories(work / "sessions");
	CHECK(watches.run("save", {list.string()}, error).has_value() && !watches.changed.get());
	CHECK(console.run("saveSessionAs", {kept.string()}, error).has_value() && !console.changes.get());

	/* Macro Input's question closed with no button (Escape): the quit stops, and
	 * the last macro saved by hand later does not go on with it */
	CHECK(!run("Macro Input's question closed with Escape, then a save by hand", [&] {
		main->setProperty("projectUnsaved", true);
		const int before = asked();
		quitProgram();
		settle();
		answerProject(true);
		CHECK(QTest::qWaitFor([&] { return macroTool->isVisible() && opened(macroAsk); }, 3000));
		CHECK(asked() == before + 1 && !opened(watchAsk) && !opened(sessionAsk));
		CHECK(QTest::qWaitForWindowExposed(macroTool));
		macroTool->requestActivate();
		QTest::qWait(100);
		QTest::keyClick(macroTool, Qt::Key_Escape);
		CHECK(QTest::qWaitFor([&] { return !opened(macroAsk); }, 3000));
		settle();
		CHECK(seen.quits == 0 && !leaving() && macros.unsavedCount.get() == 2);
		/* one saved, then the last by hand, through File > Save Selected As */
		fs::create_directories(macroFolder);
		const int64_t last = static_cast<int64_t>(macros.zones().size()) - 1;
		CHECK(macros.run("saveAs", {last - 1, (macroFolder / "first.chimeraMacro").string()}, error).has_value() && macros.unsavedCount.get() == 1);
		QMetaObject::invokeMethod(main, "saveMacroByHand", Q_ARG(QVariant, QVariant::fromValue(last)));
		CHECK(answerSave(macroSave, macroFolder / "last.chimeraMacro"));
		QTest::qWait(300);
		std::printf("Escape at Macro Input's question, then the last macro saved by hand: %d quits, leaving %s, the project asked %d times, "
		            "main %s\n", seen.quits, leaving() ? "set" : "not set", asked() - before, main->isVisible() ? "shown" : "closed");
		CHECK(macros.unsavedCount.get() == 0 && fs::exists(macroFolder / "last.chimeraMacro"));
		CHECK(seen.quits == 0 && !leaving() && asked() == before + 1 && main->isVisible());
	}));

	/* Cancel at Macro Input's question: the quit stops, the macros kept */
	CHECK(twoMacros());
	CHECK(!run("Cancel at Macro Input's question", [&] {
		main->setProperty("projectUnsaved", false);
		quitProgram();
		CHECK(QTest::qWaitFor([&] { return macroTool->isVisible() && opened(macroAsk); }, 3000));
		CHECK(click(macroTool, QStringLiteral("Cancel")));
		CHECK(QTest::qWaitFor([&] { return !opened(macroAsk); }, 3000));
		settle();
		CHECK(seen.quits == 0 && !leaving() && macroTool->isVisible() && macros.unsavedCount.get() == 2 && !macroSave->property("shown").toBool());
	}));

	/* Yes, and the first macro's save fails: the quit stops there, no other
	 * macro is asked for, and the failure stays on the status line */
	CHECK(!run("Yes at Macro Input's question, the first save failing", [&] {
		quitProgram();
		CHECK(QTest::qWaitFor([&] { return opened(macroAsk); }, 3000));
		CHECK(click(macroTool, QStringLiteral("Yes")));
		CHECK(answerSave(macroSave, work / "gone" / "first.chimeraMacro"));
		settle();
		const QString why = macrosQml.property("error").toString();
		std::printf("the first macro's save failed: %d quits, another save asked: %s, the status line: %s\n", seen.quits,
		            macroSave->property("shown").toBool() ? "yes" : "no", qPrintable(why));
		CHECK(seen.quits == 0 && !leaving() && !macroSave->property("shown").toBool() && macros.unsavedCount.get() == 2 && !why.isEmpty());
		CHECK(macroTool->isVisible());
	}));

	/* Yes, each macro saved: the program quits, and Macro Input closes with it without asking again */
	CHECK(run("Yes at Macro Input's question, every macro saved", [&] {
		quitProgram();
		CHECK(QTest::qWaitFor([&] { return opened(macroAsk); }, 3000));
		CHECK(click(macroTool, QStringLiteral("Yes")));
		CHECK(answerSave(macroSave, macroFolder / "one.chimeraMacro"));
		CHECK(answerSave(macroSave, macroFolder / "two.chimeraMacro"));
		CHECK(QTest::qWaitFor([&] { return quitWent(); }, 3000));
		CHECK(macros.unsavedCount.get() == 0 && !opened(macroAsk) && !macroTool->isVisible() && !main->isVisible());
	}));

	/* the main window's close button with a tool window floating on its own
	 * (Settings > Float From Main Window): nothing to ask, and the program
	 * quits with both, rather than running on for the floating one */
	CHECK(run("the main window closed, RAM Watch floating", [&] {
		ramWatch->setTransientParent(nullptr);
		ramWatch->show();
		CHECK(QTest::qWaitForWindowExposed(ramWatch));
		main->close();
		CHECK(QTest::qWaitFor([&] { return quitWent(); }, 3000));
		std::printf("the main window closed, RAM Watch floating: %d quits, RAM Watch %s\n", seen.quits, ramWatch->isVisible() ? "shown" : "closed");
		CHECK(seen.quits >= 1 && !ramWatch->isVisible() && !main->isVisible());
	}));
	/* closing the main window while a core window (Export Save Data) and a
	 * floating tool window are open ends the program and closes every window
	 * cleanly without leaving any hung (user-decided, 2026-12-16, issue 842) */
	CHECK(QTest::qWaitFor([&] { return session.coreWindows.get() != "[]"; }, 10000));
	CHECK(run("the main window closed, a core window and floating tool open", [&] {
		const QString openErr = coreWindows.open(QStringLiteral("kit.savedata"));
		CHECK(openErr.isEmpty());
		QPointer<QQuickWindow> coreWin = coreWindows.window(QStringLiteral("kit.savedata"));
		CHECK(coreWin != nullptr);
		if (coreWin != nullptr) CHECK(QTest::qWaitForWindowExposed(coreWin));
		ramWatch->show();
		CHECK(QTest::qWaitForWindowExposed(ramWatch));
		main->close();
		CHECK(QTest::qWaitFor([&] { return quitWent(); }, 3000));
		const bool coreClosed = coreWin.isNull() || !coreWin->isVisible();
		std::printf("the main window closed, core window + floating tool: %d quits, core window %s, RAM Watch %s\n",
		            seen.quits, coreClosed ? "closed" : "shown", ramWatch->isVisible() ? "shown" : "closed");
		CHECK(seen.quits >= 1 && coreClosed && !ramWatch->isVisible() && !main->isVisible());
	}));
	ramWatch->setTransientParent(main);

	/* the close button asks the same questions: Cancel keeps the program and the main window */
	CHECK(!run("the main window closed, the project's question cancelled", [&] {
		main->setProperty("projectUnsaved", true);
		const int before = asked();
		main->close();
		settle();
		CHECK(asked() == before + 1 && main->isVisible() && seen.quits == 0);
		answerProject(false);
		settle();
		CHECK(main->isVisible() && seen.quits == 0 && !leaving());
	}));

	/* every question answered No: the program quits, and the windows close with it without asking again */
	CHECK(watches.run("addSeparator", {std::string("not saved")}, error).has_value() && watches.changed.get());
	CHECK(console.run("saveSessionAs", {kept.string()}, error).has_value());
	CHECK(console.run("insertSeparator", {}, error).has_value() && console.changes.get());
	CHECK(twoMacros());
	CHECK(run("every question answered No", [&] {
		quitProgram();
		settle();
		answerProject(true);
		CHECK(QTest::qWaitFor([&] { return opened(watchAsk); }, 3000));
		CHECK(click(ramWatch, QStringLiteral("No")));
		CHECK(QTest::qWaitFor([&] { return opened(sessionAsk) && luaConsole->isVisible(); }, 3000));
		CHECK(click(luaConsole, QStringLiteral("No")));
		CHECK(QTest::qWaitFor([&] { return opened(macroAsk) && macroTool->isVisible(); }, 3000));
		CHECK(click(macroTool, QStringLiteral("No")));
		CHECK(QTest::qWaitFor([&] { return quitWent(); }, 3000));
		std::printf("every question answered No: main %s, RAM Watch %s, Lua Console %s, Macro Input %s; asked again: %s\n",
		            main->isVisible() ? "shown" : "closed", ramWatch->isVisible() ? "shown" : "closed", luaConsole->isVisible() ? "shown" : "closed",
		            macroTool->isVisible() ? "shown" : "closed", opened(watchAsk) || opened(sessionAsk) || opened(macroAsk) ? "yes" : "no");
		CHECK(!main->isVisible() && !ramWatch->isVisible() && !luaConsole->isVisible() && !macroTool->isVisible());
		CHECK(!opened(watchAsk) && !opened(sessionAsk) && !opened(macroAsk));
	}));

	/* Customize's box: nothing is asked, and the program quits at once
	 * (the Lua Console closed with the program, which ends its session: another, changed) */
	CHECK(console.run("saveSessionAs", {kept.string()}, error).has_value());
	CHECK(console.run("insertSeparator", {}, error).has_value());
	CHECK(watches.changed.get() && console.changes.get() && macros.unsavedCount.get() == 2);
	main->setProperty("neverAskSave", true);
	const int askedBeforeBox = asked();
	CHECK(run("Customize's box ticked", [&] {
		quitProgram();
		CHECK(QTest::qWaitFor([&] { return quitWent(); }, 3000));
		CHECK(asked() == askedBeforeBox && !opened(watchAsk) && !opened(sessionAsk) && !opened(macroAsk));
	}));
	main->setProperty("neverAskSave", false);

	/* a window refuses the quit after Qt closed the main window (Media Maker
	 * making a file): the program goes on, and the windows still open ask
	 * again. The quit's last answer comes with another Qt.callLater batch
	 * waiting: the main window is not asked about again in Qt's round */
	CHECK(watches.run("save", {list.string()}, error).has_value() && !watches.changed.get());
	CHECK(console.run("saveSessionAs", {kept.string()}, error).has_value() && !console.changes.get());
	CHECK(saveMacros("a.chimeraMacro", "b.chimeraMacro"));
	CHECK(!run("a window refusing the quit after the main window", [&] {
		busy->setProperty("busy", true);
		busy->show();
		ramWatch->show();
		CHECK(QTest::qWaitForWindowExposed(busy) && QTest::qWaitForWindowExposed(ramWatch));
		main->setProperty("projectUnsaved", true);
		const int before = asked();
		quitProgram();
		settle();
		CHECK(asked() == before + 1);
		QMetaObject::invokeMethod(main, "answerProjectWithBatchWaiting", Q_ARG(QVariant, true));
		CHECK(QTest::qWaitFor([&] { return seen.quits >= 1; }, 3000));
		settle();
		std::printf("the quit refused after the main window: %d quits, the project asked %d more times, main %s, the busy window %s, leaving %s\n",
		            seen.quits, asked() - before - 1, main->isVisible() ? "shown" : "closed", busy->isVisible() ? "shown" : "closed",
		            leaving() ? "still set" : "set back");
		CHECK(asked() == before + 1 && !main->isVisible() && busy->isVisible() && ramWatch->isVisible() && !leaving() && !quitWent());
		/* RAM Watch, still open, asks again when it is closed */
		CHECK(watches.run("addSeparator", {std::string("after")}, error).has_value() && watches.changed.get());
		ramWatch->close();
		CHECK(QTest::qWaitFor([&] { return opened(watchAsk); }, 3000));
		std::printf("RAM Watch closed after the refused quit: its question %s\n", opened(watchAsk) ? "asked" : "not asked");
		CHECK(click(ramWatch, QStringLiteral("Cancel")));
		CHECK(QTest::qWaitFor([&] { return !opened(watchAsk); }, 3000));
		CHECK(ramWatch->isVisible() && watches.changed.get());
	}));

	delete made;
	session.run("close", {}, error);
	QTest::qWaitFor([&] { return !session.isOpen.get(); }, 10000);
	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
