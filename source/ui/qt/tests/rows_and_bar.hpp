#pragma once
/* A list's rows end where its scroll bar begins, as a desktop list's do: a
 * row picked, or one with a colour of its own, was drawn under the bar
 * (issue 724). For the window tests that show a list: the bar is shown, as it
 * is when there are more rows than room, and every row drawn is measured
 * against the bar's left edge; a list whose columns are wider than it is
 * scrolled sideways to its end first (issue 796).
 *
 * A list whose columns are wider than it has a scroll bar along its bottom
 * (issue 796): scrolled to its right end, its rows end where the bar down
 * the side begins and its headings are over its columns; scrolled to its
 * last row, that row ends where the bar along the bottom begins.
 *
 * Wherever the list is scrolled, nothing of its rows is seen under either
 * bar: a bar looks the same with the rows there and with them hidden
 * (issue 826). */
#include <QColor>
#include <QCoreApplication>
#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace rows_and_bar {

/* the list's scroll bar down its side (ScrollBar.vertical), nullptr when it has none */
inline QQuickItem *barOf(QQuickItem *list)
{
	for (QQuickItem *child : list->childItems())
		if (child->inherits("QQuickScrollBar") && child->property("vertical").toBool()) return child;
	return nullptr;
}

/* the list's scroll bar along its bottom (ScrollBar.horizontal), nullptr when it has none */
inline QQuickItem *acrossOf(QQuickItem *list)
{
	for (QQuickItem *child : list->childItems())
		if (child->inherits("QQuickScrollBar") && child->property("horizontal").toBool()) return child;
	return nullptr;
}

/* how far the list scrolls sideways, 0 when its rows fit */
inline qreal sidewaysRoom(QQuickItem *list)
{
	return std::max<qreal>(0, list->property("contentWidth").toReal() + list->property("rightMargin").toReal() - list->width());
}

inline QQuickItem *rowAt(QQuickItem *list, int index)
{
	QQuickItem *row = nullptr;
	QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, index));
	return row;
}

/* a list whose columns are wider than it (issue 796): how many of these fail,
 * each said: a scroll bar along its bottom; scrolled to the right end, its
 * first row ends where the bar down the side begins (not under it, and while
 * that bar shows, not short of it) and its headings start where its rows do;
 * scrolled to the bottom, its last row ends where the bar along the bottom
 * begins */
inline int sideways(QQuickItem *list, QQuickItem *headings, const char *what)
{
	int failed = 0;
	auto fail = [&](const char *how, qreal a, qreal b) {
		std::fprintf(stderr, "  %s: %s (%.1f, %.1f)\n", what, how, a, b);
		failed++;
	};
	QQuickItem *across = acrossOf(list), *down = barOf(list);
	if (across == nullptr || !across->isVisible())
	{
		std::fprintf(stderr, "  %s: no scroll bar along its bottom\n", what);
		return 1;
	}
	const qreal room = sidewaysRoom(list), wasX = list->property("contentX").toReal(), wasY = list->property("contentY").toReal();
	const qreal originX = list->property("originX").toReal();
	list->setProperty("contentX", originX + room);
	QCoreApplication::processEvents();
	const qreal edge = down != nullptr && down->isVisible() ? down->mapToScene(QPointF(0, 0)).x() : list->mapToScene(QPointF(list->width(), 0)).x();
	QQuickItem *first = rowAt(list, 0);
	if (first == nullptr) fail("no first row", 0, 0);
	else
	{
		const qreal right = first->mapToScene(QPointF(first->width(), 0)).x(), left = first->mapToScene(QPointF(0, 0)).x();
		std::printf("%s: scrolls %.0f pixels sideways; at its end the rows end at x %.1f, the bar down the side begins at %.1f, "
		            "the headings start at x %.1f and the rows at %.1f\n", what, room, right, edge,
		            headings != nullptr ? headings->mapToScene(QPointF(0, 0)).x() : -1.0, left);
		if (room < 1) fail("does not scroll sideways", room, 0);
		if (right > edge + 0.5) fail("its rows end under the bar down the side", right, edge);
		if (down != nullptr && down->isVisible() && right < edge - 0.5) fail("its rows end short of the bar down the side", right, edge);
		if (headings != nullptr && std::abs(headings->mapToScene(QPointF(0, 0)).x() - left) > 0.5)
			fail("its headings are not over its columns", headings->mapToScene(QPointF(0, 0)).x(), left);
	}
	/* down to the last row */
	const qreal originY = list->property("originY").toReal();
	const qreal mostY = std::max<qreal>(0, list->property("contentHeight").toReal() + list->property("bottomMargin").toReal() +
	                                           list->property("topMargin").toReal() - list->height());
	list->setProperty("contentY", originY - list->property("topMargin").toReal() + mostY);
	QCoreApplication::processEvents();
	QQuickItem *last = rowAt(list, list->property("count").toInt() - 1);
	const qreal top = across->mapToScene(QPointF(0, 0)).y();
	if (last == nullptr) fail("no last row", 0, 0);
	else
	{
		const qreal bottom = last->mapToScene(QPointF(0, last->height())).y();
		std::printf("%s: scrolled down %.0f pixels, the last row ends at y %.1f, the bar along the bottom begins at %.1f\n", what,
		            mostY, bottom, top);
		if (bottom > top + 0.5) fail("its last row ends under the bar along the bottom", bottom, top);
	}
	list->setProperty("contentX", wasX);
	list->setProperty("contentY", wasY);
	QCoreApplication::processEvents();
	return failed;
}

/* the popups shown over a window (a tooltip, a menu), each by its kind and
 * place: said when a picture of the window is not what was expected */
inline QString shownPopups(QQuickWindow *window)
{
	QStringList names;
	for (QQuickItem *item : window->contentItem()->childItems())
		if (QString::fromLatin1(item->metaObject()->className()).contains(QLatin1String("Overlay")))
			for (QQuickItem *popup : item->childItems())
				if (popup->isVisible())
					names << QStringLiteral("%1 at %2,%3, %4 by %5")
						.arg(QString::fromLatin1(popup->metaObject()->className()))
						.arg(popup->x()).arg(popup->y()).arg(popup->width()).arg(popup->height());
	return names.isEmpty() ? QStringLiteral("none") : names.join(QStringLiteral("; "));
}

/* How far apart, of 255, a colour may be in the two pictures and still count
 * as the same. The software renderer does not always give one colour for one
 * blend. In CI on arm64 (2026-12-14) the two pictures differed by one level,
 * with no row near and nothing shown over the window: #e2e2e2 against
 * #e1e1e1 in a block of 22 pixels where the two grooves meet, and #efefef
 * against #f0f0f0 in one pixel of a groove's smoothed edge. On x86_64 they
 * have not differed. The likely cause, not proved: the renderer blends four
 * pixels at a time where it can and the rest one by one, the two round
 * differently on arm64, and which pixels get which hangs on how a fill is
 * cut up by what else is drawn. A row seen through a groove is tens of
 * levels apart, so two levels are allowed; the most met is printed. */
constexpr int kRounding = 2;

/* what is seen where the list's scroll bars are, scrolled to its start, its
 * middle and its end, down and sideways (issue 826): the window is pictured
 * as it is and again with the list's rows hidden, and every pixel of a bar
 * that is not a handle must be the same in both (to within the renderer's
 * rounding, kRounding), so what a bar shows does not hang on the rows under
 * it, whatever the groove looks like. The bar down the side is shown, as it
 * is when there are more rows than room. How many places show something
 * under a bar, each said; -1 when the list has no bar */
inline int seenUnderBars(QQuickItem *list, const char *what)
{
	QQuickItem *down = barOf(list), *across = acrossOf(list);
	if (down == nullptr || list->window() == nullptr)
	{
		std::fprintf(stderr, "  %s: no scroll bar down its side\n", what);
		return -1;
	}
	const QVariant was = down->property("policy");
	down->setProperty("policy", 2); // ScrollBar.AlwaysOn
	(void)QTest::qWaitFor([&] { return down->isVisible(); }, 3000);
	QTest::qWait(50);
	QList<QQuickItem *> bars;
	for (QQuickItem *bar : {down, across})
		if (bar != nullptr && bar->isVisible()) bars.push_back(bar);
	const qreal wasX = list->property("contentX").toReal(), wasY = list->property("contentY").toReal();
	const qreal originX = list->property("originX").toReal(), originY = list->property("originY").toReal();
	const qreal topMargin = list->property("topMargin").toReal();
	const qreal roomX = sidewaysRoom(list);
	const qreal roomY = std::max<qreal>(0, list->property("contentHeight").toReal() + list->property("bottomMargin").toReal() + topMargin -
	                                           list->height());
	int failed = 0, looked = 0, rounded = 0, apartMost = 0;
	for (qreal partX : {0.0, 0.5, 1.0})
		for (qreal partY : {0.0, 0.5, 1.0})
		{
			list->setProperty("contentX", originX + partX * roomX);
			list->setProperty("contentY", originY - topMargin + partY * roomY);
			QCoreApplication::processEvents();
			/* the window as it is, and again with the list's rows hidden: the bars are the
			 * list's children, not its content's, so they stay */
			auto *content = list->property("contentItem").value<QQuickItem *>();
			/* where the handles are, as text: said when a bar fails, with where they are after */
			auto handlesNow = [&] {
				QStringList places;
				for (QQuickItem *bar : bars)
					if (auto *handle = bar->property("contentItem").value<QQuickItem *>(); handle != nullptr)
					{
						const QRectF h(handle->mapToScene(QPointF(0, 0)), handle->size());
						places << QStringLiteral("%1,%2 %3 by %4").arg(h.x()).arg(h.y()).arg(h.width()).arg(h.height());
					}
				return places.join(QStringLiteral(" and "));
			};
			const QString handlesBefore = handlesNow();
			const QImage picture = list->window()->grabWindow();
			const QString popups = shownPopups(list->window());
			if (content != nullptr) content->setVisible(false);
			const QImage bare = list->window()->grabWindow();
			if (content != nullptr) content->setVisible(true);
			const qreal scale = picture.devicePixelRatio();
			/* the handles, with a pixel round them for their smoothed edges */
			QList<QRectF> handles;
			for (QQuickItem *bar : bars)
				if (auto *handle = bar->property("contentItem").value<QQuickItem *>(); handle != nullptr)
					handles.push_back(QRectF(handle->mapToScene(QPointF(0, 0)), handle->size()).adjusted(-1, -1, 1, 1));
			bool said = false;
			for (QQuickItem *bar : bars)
			{
				const QRectF r(bar->mapToScene(QPointF(0, 0)), bar->size());
				int odd = 0, left = 0, right = 0, top = 0, bottom = 0;
				QString first;
				for (int y = static_cast<int>(std::ceil(r.top())); y < static_cast<int>(std::floor(r.bottom())); y++)
					for (int x = static_cast<int>(std::ceil(r.left())); x < static_cast<int>(std::floor(r.right())); x++)
					{
						const QPointF at(x + 0.5, y + 0.5);
						if (std::any_of(handles.begin(), handles.end(), [&](const QRectF &h) { return h.contains(at); })) continue;
						const int px = static_cast<int>(x * scale), py = static_cast<int>(y * scale);
						looked++;
						const QColor with = picture.pixelColor(px, py), without = bare.pixelColor(px, py);
						if (with == without) continue;
						const int apart = std::max({std::abs(with.red() - without.red()), std::abs(with.green() - without.green()),
						                            std::abs(with.blue() - without.blue()), std::abs(with.alpha() - without.alpha())});
						if (apart <= kRounding)
						{
							rounded++;
							apartMost = std::max(apartMost, apart);
							continue;
						}
						if (odd == 0) left = right = x, top = bottom = y;
						left = std::min(left, x), right = std::max(right, x), top = std::min(top, y), bottom = std::max(bottom, y);
						if (odd < 4)
							first += QStringLiteral(" %1,%2 is %3 with the rows and %4 without;").arg(x).arg(y)
								.arg(with.name(QColor::HexArgb), without.name(QColor::HexArgb));
						odd++;
					}
				if (odd > 0)
				{
					failed++;
					std::fprintf(stderr, "  %s: scrolled %.0f sideways and %.0f down: %d pixels of the bar %s change when the rows are hidden\n",
					             what, partX * roomX, partY * roomY, odd, bar == down ? "down the side" : "along the bottom");
					/* where, and from what to what: the log is all there is of a machine nobody can look at */
					auto *under = bar->property("background").value<QQuickItem *>();
					std::fprintf(stderr, "    that bar is at %.2f,%.2f, %.2f by %.2f, on %s; the pixels that change are from %d,%d to %d,%d:%s\n",
					             r.x(), r.y(), r.width(), r.height(),
					             under != nullptr ? qPrintable(under->property("color").value<QColor>().name(QColor::HexArgb)) : "nothing",
					             left, top, right, bottom, qPrintable(first));
					if (!said)
						std::fprintf(stderr, "    the list is at %.3f,%.3f in %.3f by %.3f of content; the handles were at %s before the pictures and at %s "
						             "after; popups shown: %s; the picture is %d by %d at a scale of %.2f\n",
						             list->property("contentX").toReal(), list->property("contentY").toReal(),
						             list->property("contentWidth").toReal(), list->property("contentHeight").toReal(),
						             qPrintable(handlesBefore), qPrintable(handlesNow()), qPrintable(popups), picture.width(), picture.height(), scale);
					said = true;
				}
			}
		}
	std::printf("%s: scrolls %.0f pixels sideways and %.0f down, %lld bars shown; at 9 places, %d pixels of the bars looked at, "
	            "%d bars with something seen under them; %d pixels differ by the renderer's rounding only (%d of 255 at most, %d allowed)\n",
	            what, roomX, roomY, static_cast<long long>(bars.size()), looked, failed, rounded, apartMost, kRounding);
	down->setProperty("policy", was);
	list->setProperty("contentX", wasX);
	list->setProperty("contentY", wasY);
	QCoreApplication::processEvents();
	return failed;
}

/* with the list's scroll bar shown: how many of its rows reach past the bar's
 * left edge, each said; -1 when it has no bar or no row was drawn. With cells,
 * what a row holds is measured too (a row drawn by its cells, as TAStudio's
 * lists are) */
inline int rowsUnderBar(QQuickItem *list, const char *what, bool cells = false)
{
	QQuickItem *bar = barOf(list);
	if (bar == nullptr)
	{
		std::fprintf(stderr, "  %s: no scroll bar down its side\n", what);
		return -1;
	}
	const QVariant was = bar->property("policy");
	bar->setProperty("policy", 2); // ScrollBar.AlwaysOn
	QTest::qWaitFor([&] { return bar->isVisible(); }, 3000);
	QTest::qWait(50);
	/* a list that scrolls sideways (issue 796), scrolled to its right end */
	const qreal wasX = list->property("contentX").toReal();
	if (sidewaysRoom(list) > 0.5)
	{
		list->setProperty("contentX", list->property("originX").toReal() + sidewaysRoom(list));
		QCoreApplication::processEvents();
	}
	const qreal edge = bar->mapToScene(QPointF(0, 0)).x();
	const int count = list->property("count").toInt();
	int drawn = 0, under = 0;
	for (int i = 0; i < count; i++)
	{
		QQuickItem *row = nullptr;
		QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, i));
		if (row == nullptr || !row->isVisible() || row->width() <= 0) continue;
		drawn++;
		qreal right = row->mapToScene(QPointF(row->width(), 0)).x();
		if (cells) right = std::max(right, row->mapToScene(QPointF(row->childrenRect().right(), 0)).x());
		if (right > edge + 0.5)
		{
			under++;
			std::fprintf(stderr, "  %s: row %d ends at x %.1f, under the scroll bar from %.1f\n", what, i, right, edge);
		}
	}
	std::printf("%s: %d rows drawn, the scroll bar from x %.1f (%.0f wide), %d under it\n", what, drawn, edge, bar->width(), under);
	bar->setProperty("policy", was);
	list->setProperty("contentX", wasX);
	QCoreApplication::processEvents();
	return drawn == 0 ? -1 : under;
}

} // namespace rows_and_bar
