/* A tool window brought back (issue 704), as TAStudio's menu item brings it:
 * minimized, it comes back as it was before; off every screen, it comes back
 * whole onto one, at most as large as the screen; hidden, it is shown; already
 * whole on a screen, it stays where it is. Qt's offscreen platform, its one
 * screen.
 *   test-window-placer */
#include <QGuiApplication>
#include <QScreen>
#include <QTest>
#include <QWindow>

#include <cstdio>

#include "../window_placer.hpp"

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

void say(const char *what, const QWindow &w)
{
	const QRect f = w.frameGeometry();
	std::printf("%s: %s, states %d, frame %d,%d %dx%d\n", what, w.isVisible() ? "shown" : "hidden", int(w.windowStates()), f.x(), f.y(),
		f.width(), f.height());
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	const QRect screen = QGuiApplication::primaryScreen()->availableGeometry();
	std::printf("the screen's free area: %d,%d %dx%d\n", screen.x(), screen.y(), screen.width(), screen.height());
	chimera::qt::WindowPlacer placer;
	QWindow w;
	w.resize(300, 200);
	w.setFramePosition(screen.topLeft() + QPoint(20, 30));
	w.show();
	CHECK(QTest::qWaitForWindowExposed(&w));
	const QRect was = w.frameGeometry();

	/* whole on the screen: where it was */
	placer.bringBack(&w);
	QCoreApplication::processEvents();
	CHECK(w.isVisible() && w.frameGeometry() == was);

	/* minimized: back as it was, at its place */
	w.showMinimized();
	QCoreApplication::processEvents();
	CHECK(w.windowStates() & Qt::WindowMinimized);
	placer.bringBack(&w);
	QCoreApplication::processEvents();
	say("brought back from minimized", w);
	CHECK(w.isVisible() && !(w.windowStates() & Qt::WindowMinimized) && w.visibility() == QWindow::Windowed);
	CHECK(w.frameGeometry() == was);

	/* off every screen, far right and above: whole on the screen, its size kept */
	w.setFramePosition(QPoint(screen.right() + 3000, screen.top() - 5000));
	QCoreApplication::processEvents();
	CHECK(!screen.intersects(w.frameGeometry()));
	placer.bringBack(&w);
	QCoreApplication::processEvents();
	say("brought back from off the screen", w);
	CHECK(screen.contains(w.frameGeometry()) && w.frameGeometry().size() == was.size());

	/* minimized while off the screen, to the left: both mended */
	w.setFramePosition(QPoint(screen.left() - 2000, screen.top() + 10));
	w.showMinimized();
	QCoreApplication::processEvents();
	placer.bringBack(&w);
	QCoreApplication::processEvents();
	say("brought back from minimized off the screen", w);
	CHECK(!(w.windowStates() & Qt::WindowMinimized) && screen.contains(w.frameGeometry()));

	/* larger than the screen, half off it: as large as the screen, on it */
	w.resize(screen.width() + 400, screen.height() + 300);
	w.setFramePosition(screen.topLeft() + QPoint(screen.width() / 2, 0));
	QCoreApplication::processEvents();
	placer.bringBack(&w);
	QCoreApplication::processEvents();
	say("brought back larger than the screen", w);
	CHECK(screen.contains(w.frameGeometry()));

	/* hidden: shown */
	w.hide();
	QCoreApplication::processEvents();
	placer.bringBack(&w);
	QCoreApplication::processEvents();
	CHECK(w.isVisible());

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
