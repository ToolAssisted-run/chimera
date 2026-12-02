#pragma once
/* Chimera's Capture Mouse: while the window is active the pointer is hidden
 * over the picture, and the machine is told of a pointer of its own that
 * stays over the picture. Qt has no cursor clip and no raw mouse input, so
 * the real pointer is looked at a tick at a time: how far it moved since the
 * last tick is the movement (an analog control bound to RMouse X or Y), and
 * the pointer the machine is told of (WMouse X and Y, the buttons) moves as
 * far and stops a pixel inside the picture's edges. The real pointer is put
 * back in the middle of the picture before it gets near an edge, so the
 * movement goes on where the picture ends, as raw mouse input does (issue
 * 703). Where the pointer cannot be put back (a system that does not let a
 * program move it, or moves it only later) and while a menu or a dialog is
 * open over the window, the real pointer is the one the machine is told of,
 * kept a pixel inside the picture as before: its movement stops at the
 * edges. */

#include <QObject>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QQuickItem>
#include <QTimer>

namespace chimera::qt {

class PointerCapture : public QObject
{
	Q_OBJECT
	Q_PROPERTY(bool active READ active NOTIFY activeChanged)
	Q_PROPERTY(QPointF at READ at NOTIFY atChanged)
public:
	explicit PointerCapture(QObject *parent = nullptr);
	bool active() const { return !item_.isNull(); }
	/* where the pointer the machine is told of is, in the item */
	QPointF at() const;
	/* keeps the pointer over this item until released; what is open over the
	 * window (a menu, a dialog) is in `overlay`, and while something is, the
	 * real pointer is not put back in the middle */
	Q_INVOKABLE void confine(QQuickItem *item, QQuickItem *overlay = nullptr);
	/* with the window still active, the real pointer is put where the machine's is */
	Q_INVOKABLE void release();
	/* one look at the pointer, as the timer takes every 8 ms */
	void tick();

Q_SIGNALS:
	void activeChanged();
	/* the real pointer moved by dx, dy; `at` is where the machine's pointer is now, in the item */
	void moved(QPointF at, int dx, int dy);
	void atChanged();

private:
	QPointer<QQuickItem> item_, overlay_;
	QTimer timer_;
	/* the machine's pointer and where the real one was left, on the screen,
	 * once the window has been active since the capture began */
	QPoint at_, last_;
	bool started_ = false;
	/* the real pointer is put back in the middle: it went where it was put, this capture */
	bool centring_ = true;
};

} // namespace chimera::qt
