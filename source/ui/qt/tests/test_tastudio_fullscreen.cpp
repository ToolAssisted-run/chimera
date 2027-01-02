/* TAStudio following Main Window across fullscreen transitions (issue 856):
 * on Windows, entering or exiting fullscreen can move the main window before
 * QWindow::visibility settles (and OS maximize/restore can do the same), so
 * TAStudio must not apply those transient geometry jumps to itself while still
 * moving with normal windowed drags.
 *   test-tastudio-fullscreen */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>
#include <QVariant>

#include <cstdio>
#include <functional>

#include "chimera/vm/branches_vm.hpp"
#include "chimera/vm/customize_vm.hpp"
#include "chimera/vm/input_log.hpp"
#include "chimera/vm/piano_roll_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "../clipboard_relay.hpp"
#include "../file_places.hpp"
#include "../key_names.hpp"
#include "../piano_roll_item.hpp"
#include "../picture_item.hpp"
#include "../portal_file_chooser.hpp"
#include "../qml_view_model.hpp"
#include "../window_placer.hpp"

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

const char *const kWindow = R"(
import QtQuick
import QtQuick.Controls
import "qrc:/chimera"
ApplicationWindow {
    id: main
    width: 320; height: 240; x: 100; y: 200; visible: true
    property Component keyedItem: Component { MenuItem {} }
    property var folderOf: (k) => ""
    property bool switchingVisibility: false
    Timer { id: visibilitySettle; interval: 200; onTriggered: main.switchingVisibility = false }
    function toggleFullScreen() {
        main.switchingVisibility = true
        visibilitySettle.restart()
        main.visibility = main.visibility === Window.FullScreen ? Window.Windowed : Window.FullScreen
    }
    onVisibilityChanged: if (main.switchingVisibility) visibilitySettle.restart()
    function winOrderEnterWithToggle() {
        main.switchingVisibility = true
        visibilitySettle.restart()
        main.x = 0
        main.y = 0
        main.visibility = Window.FullScreen
    }
    function winOrderEnterRaw() {
        main.x = 0
        main.y = 0
        main.visibility = Window.FullScreen
    }
    function winOrderExit() {
        main.visibility = Window.Windowed
        main.x = 100
        main.y = 220
    }
    TAStudio {
        id: tas
        objectName: "tastudioWin"
        session: sessionCtx
        pianoRoll: rollCtx
        branches: branchesCtx
        clipboard: clipCtx
        customize: customizeCtx
        keyedItem: main.keyedItem
        folderOf: main.folderOf
        mainWindow: main
        keyNamer: keyNamerCtx
        windowPlacer: placerCtx
        visible: true
        x: 500
        y: 10
    }
}
)";

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	qmlRegisterType<qt::PianoRollItem>("Chimera", 1, 0, "PianoRollItem");
	qmlRegisterType<qt::PictureItem>("Chimera", 1, 0, "PictureItem");

	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	vm::PianoRollViewModel roll(d, inputs, session);
	vm::BranchesViewModel branches(d, inputs, session, roll);
	vm::CustomizeViewModel customize(d, session);
	qt::ClipboardRelay clipboard;
	qt::KeyNamer keyNamer;
	qt::PortalFileChooser portalChooser;
	qt::FilePlaces filePlaces;
	qt::WindowPlacer placer;

	qt::QmlViewModel sessionQml(session), rollQml(roll), branchesQml(branches), customizeQml(customize);
	QQmlApplicationEngine engine;
	engine.rootContext()->setContextProperty(QStringLiteral("portalChooser"), &portalChooser);
	engine.rootContext()->setContextProperty(QStringLiteral("filePlaces"), &filePlaces);
	engine.rootContext()->setContextProperty(QStringLiteral("sessionCtx"), &sessionQml);
	engine.rootContext()->setContextProperty(QStringLiteral("rollCtx"), &rollQml);
	engine.rootContext()->setContextProperty(QStringLiteral("branchesCtx"), &branchesQml);
	engine.rootContext()->setContextProperty(QStringLiteral("customizeCtx"), &customizeQml);
	engine.rootContext()->setContextProperty(QStringLiteral("clipCtx"), &clipboard);
	engine.rootContext()->setContextProperty(QStringLiteral("keyNamerCtx"), &keyNamer);
	engine.rootContext()->setContextProperty(QStringLiteral("placerCtx"), &placer);
	engine.loadData(kWindow);

	auto *mainWin = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(mainWin != nullptr);
	if (mainWin == nullptr) return 1;
	auto *tasWin = mainWin->findChild<QQuickWindow *>(QStringLiteral("tastudioWin"));
	CHECK(tasWin != nullptr);
	if (tasWin == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(mainWin));
	CHECK(QTest::qWaitForWindowExposed(tasWin));
	QTest::qWait(260);

	/* 1. Normal windowed move carries TAStudio along */
	tasWin->setPosition(500, 100);
	mainWin->setPosition(100, 200);
	QTest::qWait(50);
	const int baseTasX = tasWin->x(), baseTasY = tasWin->y();
	mainWin->setPosition(150, 240);
	CHECK(QTest::qWaitFor([&] { return tasWin->x() == baseTasX + 50 && tasWin->y() == baseTasY + 40; }, 1000));
	std::printf("windowed move: tas=(%d,%d)\n", tasWin->x(), tasWin->y());

	/* 2. Windows-order fullscreen entry (x,y jump to 0,0 before visibility flips) with toggleFullScreen */
	tasWin->setPosition(550, 10);
	QTest::qWait(50);
	QMetaObject::invokeMethod(mainWin, "winOrderEnterWithToggle");
	QTest::qWait(260);
	CHECK(tasWin->x() == 550 && tasWin->y() == 10);
	std::printf("after winOrderEnterWithToggle: tas=(%d,%d)\n", tasWin->x(), tasWin->y());

	/* 3. Fullscreen exit (visibility flips to Windowed before x,y restore) */
	QMetaObject::invokeMethod(mainWin, "winOrderExit");
	QTest::qWait(260);
	CHECK(tasWin->x() == 550 && tasWin->y() == 10);
	std::printf("after winOrderExit: tas=(%d,%d)\n", tasWin->x(), tasWin->y());

	/* 4. OS-initiated fullscreen/maximize without toggleFullScreen */
	QMetaObject::invokeMethod(mainWin, "winOrderEnterRaw");
	QTest::qWait(260);
	CHECK(tasWin->x() == 550 && tasWin->y() == 10);
	QMetaObject::invokeMethod(mainWin, "winOrderExit");
	QTest::qWait(260);
	CHECK(tasWin->x() == 550 && tasWin->y() == 10);
	std::printf("after winOrderEnterRaw+Exit: tas=(%d,%d)\n", tasWin->x(), tasWin->y());

	/* 5. After settling, normal windowed drags work again */
	const int settledX = tasWin->x(), settledY = tasWin->y();
	const int mainXNow = mainWin->x(), mainYNow = mainWin->y();
	mainWin->setPosition(mainXNow + 30, mainYNow + 25);
	CHECK(QTest::qWaitFor([&] { return tasWin->x() == settledX + 30 && tasWin->y() == settledY + 25; }, 1000));
	std::printf("windowed move after exit: tas=(%d,%d)\n", tasWin->x(), tasWin->y());

	/* 6. << Hide button never takes keyboard focus, so pressing Space in TAStudio
	 * does not trigger Hide after hiding and reopening it (issue 905) */
	auto *hideBtn = tasWin->findChild<QQuickItem *>(QStringLiteral("hideTAStudio"));
	auto *hideStatusBtn = tasWin->findChild<QQuickItem *>(QStringLiteral("hideTAStudioStatus"));
	CHECK(hideBtn != nullptr && hideStatusBtn != nullptr);
	if (hideBtn != nullptr && hideStatusBtn != nullptr)
	{
		CHECK(hideBtn->property("focusPolicy").toInt() == Qt::NoFocus);
		CHECK(hideStatusBtn->property("focusPolicy").toInt() == Qt::NoFocus);
		tasWin->requestActivate();
		CHECK(QTest::qWaitForWindowActive(tasWin, 1000));
		QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier,
			hideBtn->mapToScene(QPointF(hideBtn->width() / 2, hideBtn->height() / 2)).toPoint());
		CHECK(QTest::qWaitFor([&] { return !tasWin->isVisible(); }, 1000));
		CHECK(!hideBtn->hasActiveFocus());
		tasWin->setProperty("hiddenByPerson", false);
		tasWin->show();
		CHECK(QTest::qWaitForWindowExposed(tasWin, 1000));
		tasWin->requestActivate();
		CHECK(QTest::qWaitForWindowActive(tasWin, 1000));
		QTest::keyClick(tasWin, Qt::Key_Space);
		QTest::qWait(100);
		CHECK(tasWin->isVisible() && !tasWin->property("hiddenByPerson").toBool());
	}

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
