/* Capture Mouse (pointer_capture.cpp): with the pointer captured, its
 * movement goes on past the picture's edges, as raw mouse input does, while
 * the pointer the machine is told of stops a pixel inside them (issue 703:
 * a Doom game stopped turning once the pointer reached the window's edge).
 * The picture here touches the screen's right edge, as in full screen, and
 * the mouse is the offscreen platform's pointer, held to the screen as a
 * real one is. Run once as it is and once at a 1.5 scale (meson.build). */
#include "../pointer_capture.hpp"

#include <QCursor>
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QTest>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QScreen *screen = QGuiApplication::primaryScreen();
	const QRect desk = screen->geometry();
	std::printf("screen %d,%d %dx%d, scale %.2f\n", desk.x(), desk.y(), desk.width(), desk.height(), screen->devicePixelRatio());
	CHECK(desk.width() >= 400 && desk.height() >= 300);

	/* a window whose picture, 300 by 160, ends at the screen's right edge */
	QQuickWindow window;
	window.setScreen(screen);
	window.setGeometry(desk.right() + 1 - 300, desk.top() + 60, 300, 200);
	QQuickItem picture(window.contentItem());
	picture.setPosition(QPointF(0, 20));
	picture.setSize(QSizeF(300, 160));
	/* where menus and dialogs open (an ApplicationWindow's overlay), one menu in it, closed */
	QQuickItem overlay(window.contentItem());
	overlay.setSize(QSizeF(300, 200));
	QQuickItem menu(&overlay);
	menu.setVisible(false);
	window.show();
	window.requestActivate();
	CHECK(QTest::qWaitForWindowActive(&window));
	const QPoint origin = picture.mapToGlobal(QPointF(0, 0)).toPoint();
	std::printf("picture at %d,%d\n", origin.x(), origin.y());

	chimera::qt::PointerCapture capture;
	int movedX = 0, movedY = 0, told = 0;
	QPointF at(-1, -1);
	QObject::connect(&capture, &chimera::qt::PointerCapture::moved, [&](QPointF where, int dx, int dy) {
		movedX += dx;
		movedY += dy;
		at = where;
		told++;
	});
	/* the mouse moved: the pointer goes as far, but no further than the screen's edge, as a real one */
	auto push = [&](int dx, int dy) {
		const QPoint to = QCursor::pos(screen) + QPoint(dx, dy);
		QCursor::setPos(screen, std::clamp(to.x(), desk.left(), desk.right()), std::clamp(to.y(), desk.top(), desk.bottom()));
		capture.tick();
	};
	auto near = [](QPointF a, QPointF b) { return std::abs(a.x() - b.x()) <= 1 && std::abs(a.y() - b.y()) <= 1; };

	/* captured with the pointer at 100,80 in the picture: the machine's pointer starts there */
	QCursor::setPos(screen, origin + QPoint(100, 80));
	capture.confine(&picture, &overlay);
	CHECK(capture.active());
	capture.tick();
	CHECK(told == 1 && movedX == 0 && near(at, QPointF(100, 80)));

	/* moved right 140 three times, far more than there is to the screen's edge: all of it is
	 * movement, the machine's pointer stops a pixel inside the right edge, and the real one is
	 * back in the middle each time (140: from the middle, a push stops short of the screen's edge,
	 * which at a 1.5 scale is a pixel nearer than 150) */
	for (int i = 0; i < 3; i++)
	{
		push(140, 0);
		std::printf("push %d: moved %d in all, the pointer at %d,%d\n", i + 1, movedX, QCursor::pos(screen).x(), QCursor::pos(screen).y());
		CHECK(near(picture.mapFromGlobal(QPointF(QCursor::pos(screen))), QPointF(150, 80)));
	}
	std::printf("moved right %d of 420, the machine's pointer at %.0f,%.0f\n", movedX, at.x(), at.y());
	CHECK(movedX == 420 && movedY == 0);
	CHECK(near(at, QPointF(298, 80)));
	CHECK(near(capture.at(), at));
	/* back 50: the machine's pointer leaves the edge at once */
	push(-50, 0);
	CHECK(movedX == 370 && near(at, QPointF(248, 80)));
	/* small moves add up, the pointer left where it is while near the middle */
	const QPoint before = QCursor::pos(screen);
	for (int i = 0; i < 5; i++) push(0, 3);
	CHECK(movedY == 15 && near(at, QPointF(248, 95)) && QCursor::pos(screen) == before + QPoint(0, 15));
	/* down, past the bottom: the machine's pointer stops a pixel inside it */
	for (int i = 0; i < 4; i++) push(0, 60);
	CHECK(movedY == 255 && near(at, QPointF(248, 158)));

	/* a menu open over the window: the real pointer is left alone and is the machine's, kept
	 * inside as before; closed again, it goes back to the middle */
	menu.setVisible(true);
	QCursor::setPos(screen, origin + QPoint(40, 30));
	capture.tick();
	CHECK(near(at, QPointF(40, 30)) && QCursor::pos(screen) == origin + QPoint(40, 30));
	push(-100, 0);
	CHECK(near(at, QPointF(1, 30)) && near(picture.mapFromGlobal(QPointF(QCursor::pos(screen))), QPointF(1, 30)));
	menu.setVisible(false);
	const int toldBefore = told;
	push(-100, 0);
	CHECK(told == toldBefore + 1 && near(at, QPointF(1, 30)));
	CHECK(near(picture.mapFromGlobal(QPointF(QCursor::pos(screen))), QPointF(150, 80)));

	/* another window active: the pointer is left alone and nothing is told; active again, the
	 * capture starts afresh from where the pointer is, without a jump */
	QWindow other;
	other.setScreen(screen);
	other.setGeometry(desk.left(), desk.top(), 50, 50);
	other.show();
	other.requestActivate();
	CHECK(QTest::qWaitForWindowActive(&other));
	const int toldAway = told, movedAway = movedX;
	QCursor::setPos(screen, desk.topLeft() + QPoint(10, 10));
	capture.tick();
	CHECK(told == toldAway && movedX == movedAway && QCursor::pos(screen) == desk.topLeft() + QPoint(10, 10));
	window.requestActivate();
	CHECK(QTest::qWaitForWindowActive(&window));
	QCursor::setPos(screen, origin + QPoint(120, 60));
	capture.tick();
	CHECK(movedX == movedAway && near(at, QPointF(120, 60)));
	push(30, 0);
	CHECK(movedX == movedAway + 30 && near(at, QPointF(150, 60)));

	/* let go: the real pointer is put where the machine's is, and that is said once more */
	push(100, 0);
	const QPointF last = at;
	capture.release();
	CHECK(!capture.active());
	CHECK(near(picture.mapFromGlobal(QPointF(QCursor::pos(screen))), last) && near(at, last));
	/* nothing captured, the pointer is the person's */
	const QPoint free = QCursor::pos(screen) + QPoint(-200, 0);
	QCursor::setPos(screen, free);
	capture.tick();
	CHECK(QCursor::pos(screen) == free);

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
