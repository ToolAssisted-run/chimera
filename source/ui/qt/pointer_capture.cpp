#include "pointer_capture.hpp"

#include <QCursor>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QRect>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace chimera::qt {

namespace {

/* the item's place on the screen, a pixel in from each edge: where the
 * pointer may be */
bool bounds(const QQuickItem *item, QRect &out)
{
	const QPointF topLeft = item->mapToGlobal(QPointF(0, 0));
	const QPointF bottomRight = item->mapToGlobal(QPointF(item->width(), item->height()));
	const int left = static_cast<int>(std::ceil(topLeft.x())) + 1, top = static_cast<int>(std::ceil(topLeft.y())) + 1;
	const int right = static_cast<int>(std::floor(bottomRight.x())) - 2, bottom = static_cast<int>(std::floor(bottomRight.y())) - 2;
	out = QRect(QPoint(left, top), QPoint(right, bottom));
	return right > left && bottom > top;
}

QPoint inside(QPoint p, const QRect &r)
{
	return QPoint(std::clamp(p.x(), r.left(), r.right()), std::clamp(p.y(), r.top(), r.bottom()));
}

/* a menu or a dialog open: in the window's overlay, or a window of its own */
bool somethingOpen(const QQuickItem *overlay)
{
	if (overlay != nullptr)
		for (const QQuickItem *child : overlay->childItems())
			if (child->isVisible()) return true;
	for (const QWindow *w : QGuiApplication::topLevelWindows())
		if (w->isVisible() && w->type() == Qt::Popup) return true;
	return false;
}

} // namespace

PointerCapture::PointerCapture(QObject *parent) : QObject(parent)
{
	timer_.setInterval(8);
	connect(&timer_, &QTimer::timeout, this, &PointerCapture::tick);
}

QPointF PointerCapture::at() const
{
	if (!item_) return QPointF();
	return item_->mapFromGlobal(QPointF(started_ ? at_ : QCursor::pos()));
}

void PointerCapture::confine(QQuickItem *item, QQuickItem *overlay)
{
	const bool was = active();
	item_ = item;
	overlay_ = overlay;
	started_ = false;
	centring_ = true;
	if (item_) timer_.start();
	else timer_.stop();
	if (was != active()) Q_EMIT activeChanged();
}

void PointerCapture::release()
{
	/* the real pointer comes back where the machine's is, so neither jumps */
	if (item_ && started_)
	{
		const QPointF here = at();
		if (item_->window() != nullptr && item_->window()->isActive()) QCursor::setPos(at_);
		Q_EMIT moved(here, 0, 0);
		Q_EMIT atChanged();
	}
	confine(nullptr);
}

void PointerCapture::tick()
{
	if (!item_) return;
	const QQuickWindow *window = item_->window();
	QRect r;
	/* the window not active: the pointer is the person's; looked at afresh once it is again */
	if (window == nullptr || !window->isActive() || !bounds(item_, r))
	{
		started_ = false;
		return;
	}
	const bool centring = centring_ && !somethingOpen(overlay_);
	const QPoint now = QCursor::pos();
	if (!started_)
	{
		started_ = true;
		last_ = now;
		at_ = inside(now, r);
		Q_EMIT moved(at(), 0, 0);
		Q_EMIT atChanged();
	}
	else if (now != last_)
	{
		/* the machine's pointer goes as far as the real one went, and stops at the edges; while the
		 * real one is not put back in the middle, it is the real one, kept inside */
		at_ = centring ? inside(at_ + (now - last_), r) : inside(now, r);
		Q_EMIT moved(at(), now.x() - last_.x(), now.y() - last_.y());
		Q_EMIT atChanged();
	}
	/* the real pointer: back in the middle once it is a quarter of the picture from there, so a
	 * tick's movement never takes it to an edge; else kept inside */
	QPoint wanted = now;
	if (centring)
	{
		const QPoint middle = r.center();
		if (std::abs(now.x() - middle.x()) > r.width() / 4 || std::abs(now.y() - middle.y()) > r.height() / 4) wanted = middle;
	}
	else
		wanted = inside(now, r);
	last_ = now;
	if (wanted == now) return;
	QCursor::setPos(wanted);
	last_ = QCursor::pos();
	/* it did not go there (a pixel is the screen's scale rounding): kept inside from now on, as before */
	if (centring && (std::abs(last_.x() - wanted.x()) > 1 || std::abs(last_.y() - wanted.y()) > 1)) centring_ = false;
}

} // namespace chimera::qt
