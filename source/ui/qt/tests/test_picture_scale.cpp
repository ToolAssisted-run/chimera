/* Integer scale on a scaled screen: the picture grown by whole steps of the
 * screen's own pixels, so each of the game's pixels is the same number of
 * them (chosen by the maintainer, 2026-12-15). On a screen scaled to 125%,
 * whole steps of Qt's scaled units were 1.25 of a screen pixel each: a
 * picture grown 6 times had game pixels 7 and 8 screen pixels wide in turn.
 * Run with QT_SCALE_FACTOR unset, 1.25 and 1.5 to imitate such screens. The
 * picture is a 16 by 8 checkerboard, drawn sharp, below a strip a fraction of
 * a screen pixel tall (as the menu bar can be), with integer scale on; the
 * window is shot and each square of the board must be the same whole number
 * of screen pixels, across and down, and the largest that fits.
 * Then, the window left idle, the item is told the screen's scale changed (as
 * Qt tells it when the window moves to a screen of another scale) and must be
 * painted again: a paused machine sends no frame that would do it. This
 * proves the item's answer to that notice, not that a real change of screen
 * sends it; Qt's offscreen screen cannot change its scale while running. */
#include <QGuiApplication>
#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <vector>

#include "../picture_item.hpp"
#include "../qml_view_model.hpp"

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

bool whole(double v) { return std::fabs(v - std::round(v)) < 1e-6; }

/* the lengths of the runs of one colour along a line of the shot, from a to b */
std::vector<int> runs(const QImage &shot, bool across, int at, int a, int b)
{
	std::vector<int> out;
	QRgb last = 0;
	for (int i = a; i < b; i++)
	{
		const QRgb c = across ? shot.pixel(i, at) : shot.pixel(at, i);
		if (out.empty() || c != last) out.push_back(0);
		out.back()++;
		last = c;
	}
	return out;
}

/* the picture's item, with the notice of a new scale given by hand and its paints counted */
class TellableItem : public chimera::qt::PictureItem
{
public:
	using PictureItem::PictureItem;
	std::atomic<int> paints{0};
	void tellRatio(qreal ratio) { itemChange(ItemDevicePixelRatioHasChanged, ItemChangeData(ratio)); }

protected:
	QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *data) override
	{
		paints++;
		return PictureItem::updatePaintNode(old, data);
	}
};

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQuickWindow window;
	window.resize(103, 88);
	window.show();
	CHECK(QTest::qWaitForWindowExposed(&window));
	const double ratio = window.effectiveDevicePixelRatio();

	chimera::vm::Picture picture;
	chimera::vm::Signal<> changed;
	chimera::qt::QmlPicture source(picture, changed, nullptr);
	/* below a strip 7.4 units tall: at 125% it ends 9.25 screen pixels down */
	auto *item = new TellableItem(window.contentItem());
	item->setPosition(QPointF(0, 7.4));
	item->setSize(QSizeF(103, 80));
	item->setSmoothScaling(false);
	item->setFit({{QStringLiteral("aspectMode"), 0}, {QStringLiteral("integerScale"), 1}, {QStringLiteral("letterbox"), 1}});
	item->setSource(&source);
	const int w = 16, h = 8;
	std::vector<uint32_t> board(static_cast<size_t>(w) * h);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) board[static_cast<size_t>(y) * w + x] = (x + y) % 2 ? 0xFF2040E0u : 0xFFE0C020u;
	picture.publish(board.data(), w, h, 0, 0);
	changed.emit();
	CHECK(QTest::qWaitFor([&] { return item->shownRect().width() > 0; }, 5000));
	QTest::qWait(100);

	/* where it is drawn, in the screen's pixels */
	const QRectF shown = item->shownRect();
	const QPointF origin = item->mapToScene(QPointF(0, 0));
	const double x0 = (origin.x() + shown.x()) * ratio, y0 = (origin.y() + shown.y()) * ratio;
	const double across = shown.width() * ratio / w, down = shown.height() * ratio / h;
	/* the largest whole step that fits the item's area in the screen's pixels */
	const int fits = static_cast<int>(std::floor(std::min(item->width() * ratio / w, item->height() * ratio / h) + 1e-9));
	std::printf("picture scale: at %g, drawn at %g,%g, each game pixel %g by %g screen pixels (%d fits)\n", ratio, x0, y0, across,
		down, fits);
	CHECK(whole(x0) && whole(y0));
	CHECK(whole(across) && whole(down) && across == down);
	CHECK(std::lround(across) == fits);

	/* the shot: every square the same whole number of screen pixels, across a row and down a column */
	const QImage shot = window.grabWindow();
	CHECK(!shot.isNull());
	if (!shot.isNull())
	{
		const int left = static_cast<int>(std::lround(x0)), top = static_cast<int>(std::lround(y0));
		const int right = static_cast<int>(std::lround(x0 + shown.width() * ratio)), bottom = static_cast<int>(std::lround(y0 + shown.height() * ratio));
		CHECK(right <= shot.width() && bottom <= shot.height());
		if (right <= shot.width() && bottom <= shot.height())
		{
			const std::vector<int> row = runs(shot, true, (top + bottom) / 2, left, right);
			const std::vector<int> column = runs(shot, false, (left + right) / 2, top, bottom);
			auto said = [](const std::vector<int> &r) {
				QString s;
				for (int n : r) s += QString::number(n) + QLatin1Char(' ');
				return s;
			};
			std::printf("picture scale: a row's squares %s\npicture scale: a column's squares %s\n", qPrintable(said(row)), qPrintable(said(column)));
			CHECK(row.size() == static_cast<size_t>(w) && column.size() == static_cast<size_t>(h));
			for (int n : row) CHECK(n == fits);
			for (int n : column) CHECK(n == fits);
		}
	}
	/* idle: no paint for half a second, then the notice of a new scale */
	int idle = item->paints.load();
	for (int waited = 0; waited < 5000; waited += 500)
	{
		QTest::qWait(500);
		if (item->paints.load() == idle) break;
		idle = item->paints.load();
	}
	item->tellRatio(ratio * 2);
	const bool painted = QTest::qWaitFor([&] { return item->paints.load() > idle; }, 2000);
	std::printf("picture scale: told of a new scale while idle, painted again: %s\n", painted ? "yes" : "no");
	CHECK(painted);
	std::printf("picture scale: %d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
