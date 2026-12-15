/* The questions asked before the program quits (QuitQuestions.qml,
 * user-decided 2026-12-15): the project's first, then RAM Watch's and the Lua
 * Console's own questions, each window shown for its question, and then the
 * program quits. Cancel at any of them stops the quit and leaves the changes;
 * No goes on to the next; a save that fails stops the quit and keeps the
 * window and its changes, on the way out and when the window itself is
 * closed. Once every question is answered, the windows close with the
 * program without asking again. Customize's box skips them all. A quit that
 * Qt called off with the main window still shown asks again next time.
 * The tool windows are the program's, over the view models the program
 * uses; the project's question is played by the test, and so is Qt's quit,
 * which closes every window that was shown and is called off when one
 * refuses (QGuiApplication's Quit event). The clicks are real ones, through
 * Qt's test module.
 *   test-quit-questions <work folder> */
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

#include "chimera/vm/input_log.hpp"
#include "chimera/vm/lua_bridge.hpp"
#include "chimera/vm/lua_console_vm.hpp"
#include "chimera/vm/ram_watch_vm.hpp"
#include "chimera/vm/session_vm.hpp"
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

/* the main window as Main.qml has it for quitting, with the project's
 * question played by the test: asked when the project is unsaved, answered
 * No by answerProject(true) and Cancel by answerProject(false) */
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
    QuitQuestions {
        id: quit
        window: root
        askProject: (then) => {
            if (!root.projectUnsaved || root.neverAskSave) { then(); return }
            root.projectAsked++
            root.projectThen = then
        }
        projectAsks: root.projectUnsaved && !root.neverAskSave
        tools: [ramWatchWindow, luaConsoleWindow]
        skip: root.neverAskSave
    }
    RamWatch { id: ramWatchWindow; vm: watches; visible: false; quitting: root.leaving }
    LuaConsole { id: luaConsoleWindow; vm: console; visible: false; quitting: root.leaving; width: 700; height: 400 }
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

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	if (argc < 2)
	{
		std::fprintf(stderr, "usage: test-quit-questions <work folder>\n");
		return 2;
	}
	QQuickStyle::setStyle(QStringLiteral("Fusion"));
	const fs::path work = fs::absolute(argv[1]);
	std::error_code ec;
	fs::remove_all(work, ec);
	fs::create_directories(work / "lists");
	fs::create_directories(work / "sessions");

	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	vm::RamWatchViewModel watches(d, session);
	qt::QmlViewModel watchesQml(watches);
	vm::LuaBridge lua;
	vm::LuaConsoleViewModel console(d, lua);
	qt::QmlViewModel consoleQml(console);
	std::string error;

	/* a watch list and a Lua Console session, each saved to its file and changed since */
	const fs::path list = work / "lists" / "kept.wch", kept = work / "sessions" / "kept.luases";
	CHECK(watches.run("addSeparator", {std::string("saved")}, error).has_value());
	CHECK(watches.run("save", {list.string()}, error).has_value() && !watches.changed.get());
	CHECK(watches.run("addSeparator", {std::string("not saved")}, error).has_value() && watches.changed.get());
	CHECK(console.run("saveSessionAs", {kept.string()}, error).has_value() && !console.changes.get());
	CHECK(console.run("insertSeparator", {}, error).has_value() && console.changes.get());

	QQmlEngine engine;
	engine.rootContext()->setContextProperty(QStringLiteral("watches"), &watchesQml);
	engine.rootContext()->setContextProperty(QStringLiteral("console"), &consoleQml);
	/* Qt's quit, as QQmlApplicationEngine has Qt.quit() reach it (queued): every
	 * window that was shown closed in turn, called off at the first that refuses */
	int quits = 0;
	bool quitWent = false, callOff = false;
	QObject::connect(&engine, &QQmlEngine::quit, [&] {
		quits++;
		QMetaObject::invokeMethod(&app, [&] {
			if (callOff) return;
			for (QWindow *w : QGuiApplication::topLevelWindows())
				if (w->handle() != nullptr && w->isVisible() && !w->close()) return;
			quitWent = true;
		}, Qt::QueuedConnection);
	});
	QQmlComponent component(&engine);
	component.setData(kWindow, QUrl(QStringLiteral("qrc:/quit-questions-test.qml")));
	QObject *made = component.create();
	if (made == nullptr) std::fprintf(stderr, "%s\n", qPrintable(component.errorString()));
	auto *main = qobject_cast<QQuickWindow *>(made);
	CHECK(main != nullptr);
	if (main == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(main));
	auto *ramWatch = main->findChild<QQuickWindow *>(QStringLiteral("ramWatchWindow"));
	auto *luaConsole = main->findChild<QQuickWindow *>(QStringLiteral("luaConsoleWindow"));
	CHECK(ramWatch != nullptr && luaConsole != nullptr);
	if (ramWatch == nullptr || luaConsole == nullptr) return 1;
	QObject *watchAsk = ramWatch->findChild<QObject *>(QStringLiteral("askSaveDialog"));
	QObject *sessionAsk = luaConsole->findChild<QObject *>(QStringLiteral("askSaveDialog"));
	CHECK(watchAsk != nullptr && sessionAsk != nullptr);
	if (watchAsk == nullptr || sessionAsk == nullptr) return 1;
	auto leaving = [&] { return main->property("leaving").toBool(); };
	auto quitProgram = [&] { QMetaObject::invokeMethod(main, "quitProgram"); };
	auto answerProject = [&](bool no) { QMetaObject::invokeMethod(main, "answerProject", Q_ARG(QVariant, no)); };
	auto settle = [] { QTest::qWait(150); };

	/* the project first: nothing else is asked until it is answered, and Cancel there stops the quit */
	main->setProperty("projectUnsaved", true);
	quitProgram();
	settle();
	CHECK(main->property("projectAsked").toInt() == 1 && !opened(watchAsk) && !ramWatch->isVisible() && quits == 0);
	answerProject(false);
	settle();
	CHECK(quits == 0 && !leaving() && !opened(watchAsk));

	/* No to the project: RAM Watch is shown with its question; Cancel there stops the quit, the list kept */
	quitProgram();
	settle();
	answerProject(true);
	CHECK(QTest::qWaitFor([&] { return ramWatch->isVisible() && opened(watchAsk); }, 3000));
	std::printf("the project answered No: RAM Watch %s, its question %s\n", ramWatch->isVisible() ? "shown" : "hidden",
	            opened(watchAsk) ? "open" : "not open");
	CHECK(!opened(sessionAsk) && quits == 0);
	CHECK(click(ramWatch, QStringLiteral("Cancel")));
	CHECK(QTest::qWaitFor([&] { return !opened(watchAsk); }, 3000));
	settle();
	CHECK(quits == 0 && !leaving() && watches.changed.get() && watches.count.get() == 2 && !opened(sessionAsk));
	std::printf("Cancel in RAM Watch: %d quits, the list %s with %lld rows\n", quits, watches.changed.get() ? "still changed" : "let go",
	            static_cast<long long>(watches.count.get()));

	/* a save that fails stops the quit: Yes, the list's folder gone, keeps the window, the list and its changes */
	main->setProperty("projectUnsaved", false);
	fs::remove_all(work / "lists", ec);
	quitProgram();
	CHECK(QTest::qWaitFor([&] { return opened(watchAsk); }, 3000));
	CHECK(click(ramWatch, QStringLiteral("Yes")));
	CHECK(QTest::qWaitFor([&] { return !opened(watchAsk); }, 3000));
	settle();
	std::printf("Yes in RAM Watch, the save failed: %d quits, the window %s, the list %s, Lua Console asked: %s\n", quits,
	            ramWatch->isVisible() ? "shown" : "hidden", watches.changed.get() ? "still changed" : "let go", opened(sessionAsk) ? "yes" : "no");
	CHECK(quits == 0 && !leaving() && ramWatch->isVisible() && watches.changed.get() && watches.count.get() == 2 && !opened(sessionAsk));

	/* and so does closing the window itself: Yes with the save failing leaves it open, the changes kept */
	ramWatch->close();
	CHECK(QTest::qWaitFor([&] { return opened(watchAsk); }, 3000));
	CHECK(click(ramWatch, QStringLiteral("Yes")));
	CHECK(QTest::qWaitFor([&] { return !opened(watchAsk); }, 3000));
	settle();
	std::printf("RAM Watch closed, Yes, the save failed: the window %s, the list %s\n", ramWatch->isVisible() ? "shown" : "hidden",
	            watches.changed.get() ? "still changed" : "let go");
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
	settle();
	CHECK(console.changes.get());

	/* a quit Qt called off with the main window still shown: the next quit asks again */
	main->setProperty("projectUnsaved", true);
	callOff = true;
	quitProgram();
	settle();
	answerProject(true);
	CHECK(QTest::qWaitFor([&] { return opened(watchAsk); }, 3000));
	CHECK(click(ramWatch, QStringLiteral("No")));
	CHECK(QTest::qWaitFor([&] { return opened(sessionAsk) && luaConsole->isVisible(); }, 3000));
	CHECK(click(luaConsole, QStringLiteral("No")));
	CHECK(QTest::qWaitFor([&] { return quits == 1; }, 3000));
	settle();
	std::printf("every question answered No, the quit called off: %d quit, the main window %s, leaving %s\n", quits,
	            main->isVisible() ? "shown" : "hidden", leaving() ? "still set" : "set back");
	CHECK(main->isVisible() && !leaving() && !quitWent);
	const int askedBefore = main->property("projectAsked").toInt();
	quitProgram();
	settle();
	CHECK(main->property("projectAsked").toInt() == askedBefore + 1);
	answerProject(false);
	settle();
	callOff = false;

	/* every question answered No: the program quits, and the windows close with it without asking again */
	quitProgram();
	settle();
	answerProject(true);
	CHECK(QTest::qWaitFor([&] { return opened(watchAsk); }, 3000));
	CHECK(click(ramWatch, QStringLiteral("No")));
	CHECK(QTest::qWaitFor([&] { return opened(sessionAsk); }, 3000));
	CHECK(click(luaConsole, QStringLiteral("No")));
	CHECK(QTest::qWaitFor([&] { return quitWent; }, 3000));
	settle();
	std::printf("every question answered No: %d quits, the quit %s; main %s, RAM Watch %s, Lua Console %s; asked again: %s\n", quits,
	            quitWent ? "went through" : "was called off", main->isVisible() ? "shown" : "closed", ramWatch->isVisible() ? "shown" : "closed",
	            luaConsole->isVisible() ? "shown" : "closed", opened(watchAsk) || opened(sessionAsk) ? "yes" : "no");
	CHECK(quits == 2 && quitWent && leaving() && !main->isVisible() && !ramWatch->isVisible() && !luaConsole->isVisible());
	CHECK(!opened(watchAsk) && !opened(sessionAsk));

	/* Customize's box: nothing is asked, and the program quits at once */
	quitWent = false;
	main->setProperty("leaving", false);
	main->show();
	CHECK(QTest::qWaitForWindowExposed(main));
	/* (the Lua Console closed with the program, which ends its session: another, changed) */
	fs::create_directories(work / "sessions");
	CHECK(console.run("saveSessionAs", {kept.string()}, error).has_value());
	CHECK(console.run("insertSeparator", {}, error).has_value());
	CHECK(watches.changed.get() && console.changes.get());
	main->setProperty("neverAskSave", true);
	const int asked = main->property("projectAsked").toInt();
	quitProgram();
	CHECK(QTest::qWaitFor([&] { return quitWent; }, 3000));
	std::printf("Customize's box ticked: %d quits, the project asked %d more times, RAM Watch %s\n", quits,
	            main->property("projectAsked").toInt() - asked, ramWatch->isVisible() ? "shown" : "not shown");
	CHECK(quits == 3 && main->property("projectAsked").toInt() == asked && !ramWatch->isVisible() && !opened(watchAsk) && !opened(sessionAsk));

	delete made;
	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
