/* The Sound Configuration window over the view model the program uses
 * (issue 813): a change made in it is heard at once, while the window is
 * still open - the volume slider moved with the keys, a box ticked with the
 * mouse - and OK keeps it; Cancel, or the window closed any other way, puts
 * every sound setting back as it was when the window opened.
 *   test-sound-window */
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
#include "chimera/vm/session_vm.hpp"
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

/* opened as the main window opens it: made hidden, then shown */
const char *const kWindow = R"(
import QtQuick
import "qrc:/chimera"
SoundConfig { session: sessionVm; visible: false }
)";

QQuickItem *named(QQuickWindow *window, const char *name)
{
	return window->findChild<QQuickItem *>(QString::fromLatin1(name));
}

/* a press of the mouse in the middle of an item */
void click(QQuickWindow *window, QQuickItem *item)
{
	const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
	QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, at.toPoint());
}

/* the volume slider moved a step at a time with the keys, as a person can */
void slide(QQuickWindow *window, QQuickItem *slider, int steps)
{
	slider->forceActiveFocus();
	for (int i = 0; i < (steps < 0 ? -steps : steps); i++) QTest::keyClick(window, steps < 0 ? Qt::Key_Down : Qt::Key_Up);
}

bool open(QQuickWindow *window)
{
	window->setVisible(true);
	if (!QTest::qWaitForWindowExposed(window)) return false;
	window->requestActivate();
	return QTest::qWaitForWindowActive(window);
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQuickStyle::setStyle(QStringLiteral("Fusion"));
	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	qt::QmlViewModel sessionQml(session);
	session.volume.set(60);
	session.fastVolume.set(50);

	QQmlApplicationEngine engine;
	engine.rootContext()->setContextProperty(QStringLiteral("sessionVm"), &sessionQml);
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	QQuickItem *slider = named(window, "volume-slider"), *fastBox = named(window, "soundFastOn-box"), *masterBox = named(window, "soundOnBox");
	QQuickItem *ok = named(window, "soundOk"), *cancel = named(window, "soundCancel");
	CHECK(slider != nullptr && fastBox != nullptr && masterBox != nullptr && ok != nullptr && cancel != nullptr);
	if (slider == nullptr || fastBox == nullptr || masterBox == nullptr || ok == nullptr || cancel == nullptr) return 1;

	/* moved, then Cancel: heard while the window is open, and put back after */
	CHECK(open(window));
	slide(window, slider, 5);
	CHECK(QTest::qWaitFor([&] { return session.volume.get() == 65; }, 2000));
	std::printf("the slider moved up 5 with the window open: volume %lld, the machine plays at %lld\n",
		static_cast<long long>(session.volume.get()), static_cast<long long>(session.heardVolume(false)));
	CHECK(window->isVisible() && session.heardVolume(false) == 65);
	/* RW & FF ticked off: fast forward is silent at once */
	CHECK(session.heardVolume(true) == 32);
	click(window, fastBox);
	CHECK(QTest::qWaitFor([&] { return !session.soundFastOn.get(); }, 2000));
	CHECK(window->isVisible() && session.heardVolume(true) == 0);
	click(window, cancel);
	CHECK(QTest::qWaitFor([&] { return !window->isVisible(); }, 2000));
	std::printf("after Cancel: volume %lld, RW & FF %s, the machine plays at %lld (%lld fast forwarding)\n",
		static_cast<long long>(session.volume.get()), session.soundFastOn.get() ? "on" : "off",
		static_cast<long long>(session.heardVolume(false)), static_cast<long long>(session.heardVolume(true)));
	CHECK(session.volume.get() == 60 && session.soundFastOn.get());
	CHECK(session.heardVolume(false) == 60 && session.heardVolume(true) == 30);

	/* moved, then OK: kept */
	CHECK(open(window));
	CHECK(slider->property("value").toInt() == 60);
	slide(window, slider, -10);
	CHECK(QTest::qWaitFor([&] { return session.volume.get() == 50; }, 2000));
	CHECK(session.heardVolume(false) == 50);
	click(window, ok);
	CHECK(QTest::qWaitFor([&] { return !window->isVisible(); }, 2000));
	std::printf("after OK: volume %lld, the machine plays at %lld\n", static_cast<long long>(session.volume.get()),
		static_cast<long long>(session.heardVolume(false)));
	CHECK(session.volume.get() == 50 && session.heardVolume(false) == 50);

	/* Sound Master Enable ticked off is silent at once; the window closed by its
	 * title bar, not by OK, puts it back on */
	CHECK(open(window));
	click(window, masterBox);
	CHECK(QTest::qWaitFor([&] { return !session.soundOn.get(); }, 2000));
	CHECK(session.heardVolume(false) == 0);
	window->close();
	CHECK(QTest::qWaitFor([&] { return !window->isVisible(); }, 2000));
	std::printf("Sound Master Enable off, then the window closed: sound %s, the machine plays at %lld\n",
		session.soundOn.get() ? "on" : "off", static_cast<long long>(session.heardVolume(false)));
	CHECK(session.soundOn.get() && session.volume.get() == 50 && session.heardVolume(false) == 50);

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
