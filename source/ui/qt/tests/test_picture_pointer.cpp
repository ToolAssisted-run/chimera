/* The pointer over the picture, as the machine is told of it
 * (PicturePointer.qml): a button let go is told where the pointer was, not
 * where Qt's emptied point says (0,0), and a pointer that leaves stays
 * where it was last seen. A Flash game in Ruffle took a button let go in the
 * window's corner as no click (issue 424). The wheel turned over it is said,
 * up and down, a mouse's notches and a trackpad's small steps alike, for a
 * notch to press what the wheel is bound to (issue 757). Real mouse events,
 * through Qt's test module, and wheel events as the platform sends them. */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTest>
#include <QPointingDevice>
#include <QVariantList>
#include <QWheelEvent>

#include <cstdio>

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

const char *const kWindow = R"(
import QtQuick
import "qrc:/chimera"
Window {
    width: 200; height: 200; visible: true
    // what the pointer said, each [x, y, buttons], and the wheel's turns
    property var told: []
    property var turns: []
    PicturePointer {
        anchors.fill: parent
        onNoted: (at, buttons) => told.push([at.x, at.y, buttons])
        onWheeled: (delta) => turns.push(delta)
    }
}
)";

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQmlApplicationEngine engine;
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(window));
	/* the last thing told, or the last told of the buttons (a move may come after a release) */
	auto last = [&](bool buttonsOnly) {
		const QVariantList told = window->property("told").toList();
		for (qsizetype i = told.size() - 1; i >= 0; i--)
			if (!buttonsOnly || told[i].toList().value(2).toInt() >= 0) return told[i].toList();
		return QVariantList();
	};
	auto said = [](const QVariantList &l, double x, double y, int buttons) {
		return l.size() == 3 && l[0].toDouble() == x && l[1].toDouble() == y && l[2].toInt() == buttons;
	};
	auto is = [&](double x, double y, int buttons) { return said(last(buttons >= 0), x, y, buttons); };

	QTest::mouseMove(window, QPoint(50, 60));
	CHECK(QTest::qWaitFor([&] { return is(50, 60, -1); }, 2000));
	QTest::mousePress(window, Qt::LeftButton, {}, QPoint(50, 60));
	CHECK(QTest::qWaitFor([&] { return is(50, 60, 1); }, 2000));
	/* let go: no button held, still at 50,60 - Qt's own point is at 0,0 by then */
	QTest::mouseRelease(window, Qt::LeftButton, {}, QPoint(50, 60));
	CHECK(QTest::qWaitFor([&] { return is(50, 60, 0); }, 2000));
	QTest::qWait(100);
	bool cornered = false;
	for (const QVariant &v : window->property("told").toList())
	{
		const QVariantList l = v.toList();
		cornered = cornered || (l.size() == 3 && l[0].toDouble() == 0 && l[1].toDouble() == 0);
	}
	CHECK(!cornered);
	/* moved and pressed again: told as before */
	QTest::mouseMove(window, QPoint(120, 30));
	CHECK(QTest::qWaitFor([&] { return is(120, 30, -1); }, 2000));
	QTest::mousePress(window, Qt::RightButton, {}, QPoint(120, 30));
	CHECK(QTest::qWaitFor([&] { return is(120, 30, 2); }, 2000));
	QTest::mouseRelease(window, Qt::RightButton, {}, QPoint(120, 30));
	CHECK(QTest::qWaitFor([&] { return is(120, 30, 0); }, 2000));

	/* the wheel: a notch up (away from the person), a notch down, a trackpad's
	 * small step, and a sideways turn, which is not the wheel's up or down */
	auto wheel = [&](QPoint angle) {
		QWheelEvent e(QPointF(120, 30), window->mapToGlobal(QPointF(120, 30)), QPoint(), angle, Qt::NoButton, Qt::NoModifier,
			Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(window, &e);
	};
	auto wheels = [&] {
		QString out;
		for (const QVariant &v : window->property("turns").toList()) out += QString::number(v.toInt()) + " ";
		return out;
	};
	wheel(QPoint(0, 120));
	wheel(QPoint(0, -120));
	wheel(QPoint(0, 15));
	wheel(QPoint(120, 0));
	CHECK(QTest::qWaitFor([&] { return wheels() == "120 -120 15 "; }, 2000));
	QTest::qWait(100);
	CHECK(wheels() == "120 -120 15 ");

	std::printf("picture pointer: %d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
