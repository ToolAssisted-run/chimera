#pragma once
/* A list's rows end where its scroll bar begins, as a desktop list's do: a
 * row picked, or one with a colour of its own, was drawn under the bar
 * (issue 724). For the window tests that show a list: the bar is shown, as it
 * is when there are more rows than room, and every row drawn is measured
 * against the bar's left edge. */
#include <QCoreApplication>
#include <QQuickItem>
#include <QTest>

#include <algorithm>
#include <cstdio>

namespace rows_and_bar {

/* the list's scroll bar down its side (ScrollBar.vertical), nullptr when it has none */
inline QQuickItem *barOf(QQuickItem *list)
{
	for (QQuickItem *child : list->childItems())
		if (child->inherits("QQuickScrollBar") && child->property("vertical").toBool()) return child;
	return nullptr;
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
	QCoreApplication::processEvents();
	return drawn == 0 ? -1 : under;
}

} // namespace rows_and_bar
