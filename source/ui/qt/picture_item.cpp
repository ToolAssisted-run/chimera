#include "picture_item.hpp"

#include <QImage>
#include <QPainter>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "qml_view_model.hpp"

namespace chimera::qt {

PictureItem::PictureItem(QQuickItem *parent) : QQuickItem(parent)
{
	setFlag(ItemHasContents, true);
}

QObject *PictureItem::source() const { return source_.data(); }

void PictureItem::setSource(QObject *source)
{
	QmlPicture *p = qobject_cast<QmlPicture *>(source);
	if (p == source_) return;
	disconnect(watch_);
	source_ = p;
	if (p != nullptr) watch_ = connect(p, &QmlPicture::changed, this, &QQuickItem::update);
	Q_EMIT sourceChanged();
	update();
}

void PictureItem::setSmoothScaling(bool on)
{
	if (on == smooth_) return;
	smooth_ = on;
	Q_EMIT smoothScalingChanged();
	update();
}

void PictureItem::setFit(const QVariantMap &fit)
{
	if (fit == fitMap_) return;
	fitMap_ = fit;
	auto number = [&](const char *name, double otherwise) {
		const auto it = fit.find(QString::fromLatin1(name));
		return it == fit.end() ? otherwise : it->toDouble();
	};
	vm::DisplayFit f;
	f.aspectMode = static_cast<int>(number("aspectMode", 1));
	f.customWidth = static_cast<int>(number("customWidth", 0));
	f.customHeight = static_cast<int>(number("customHeight", 0));
	f.ratioX = number("ratioX", 4);
	f.ratioY = number("ratioY", 3);
	f.letterbox = number("letterbox", 1) != 0;
	f.integerScale = number("integerScale", 0) != 0;
	f.cropLeft = static_cast<int>(number("cropLeft", 0));
	f.cropTop = static_cast<int>(number("cropTop", 0));
	f.cropRight = static_cast<int>(number("cropRight", 0));
	f.cropBottom = static_cast<int>(number("cropBottom", 0));
	f.padLeft = static_cast<int>(number("padLeft", 0));
	f.padTop = static_cast<int>(number("padTop", 0));
	f.padRight = static_cast<int>(number("padRight", 0));
	f.padBottom = static_cast<int>(number("padBottom", 0));
	f.clientLeft = static_cast<int>(number("clientLeft", 0));
	f.clientTop = static_cast<int>(number("clientTop", 0));
	f.clientRight = static_cast<int>(number("clientRight", 0));
	f.clientBottom = static_cast<int>(number("clientBottom", 0));
	f.prescale = static_cast<int>(number("prescale", 1));
	f.autoPrescale = number("autoPrescale", 0) != 0;
	fit_ = f;
	fitNew_ = true;
	Q_EMIT fitChanged();
	update();
}

void PictureItem::placedAt(QRectF shown, QRectF source, QRectF surface)
{
	if (shown == shownRect_ && source == source_rect_ && surface == surfaceRect_) return;
	shownRect_ = shown;
	source_rect_ = source;
	surfaceRect_ = surface;
	Q_EMIT placementChanged();
}

void PictureItem::sizeSeen(int width, int height, int frameWidth, int frameHeight)
{
	if (width == pictureWidth_ && height == pictureHeight_ && frameWidth == frameWidth_ && frameHeight == frameHeight_) return;
	pictureWidth_ = width;
	pictureHeight_ = height;
	frameWidth_ = frameWidth;
	frameHeight_ = frameHeight;
	Q_EMIT pictureSizeChanged();
}

PictureItem::Drawn PictureItem::drawnAs(const uint32_t *pixels, int width, int height, double shownWidth, double shownHeight) const
{
	Drawn d;
	const int areaW = std::max(1, qRound(this->width())), areaH = std::max(1, qRound(this->height()));
	d.image = QImage(areaW, areaH, QImage::Format_RGB32);
	d.image.fill(Qt::black);
	if (pixels == nullptr || width <= 0 || height <= 0) return d;
	/* as updatePaintNode draws it: grown by whole steps, then placed, sharp or smoothed */
	int stepX = 1, stepY = 1;
	fit_.prescaleSteps(width, height, shownWidth, shownHeight, areaW, areaH, smooth_, kLargestSide, stepX, stepY);
	QImage frame(reinterpret_cast<const uchar *>(pixels), width, height, width * 4, QImage::Format_RGB32);
	if (stepX != 1 || stepY != 1) frame = frame.scaled(width * stepX, height * stepY, Qt::IgnoreAspectRatio, Qt::FastTransformation);
	const vm::DisplayFit::Rect from = fit_.source(width, height);
	const vm::DisplayFit::Rect to = fit_.place(width, height, shownWidth, shownHeight, areaW, areaH);
	const vm::DisplayFit::Rect all = fit_.surface(width, height, shownWidth, shownHeight, areaW, areaH);
	QPainter p(&d.image);
	p.setRenderHint(QPainter::SmoothPixmapTransform, smooth_);
	p.drawImage(QRectF(to.x, to.y, to.w, to.h), frame, QRectF(from.x * stepX, from.y * stepY, from.w * stepX, from.h * stepY));
	d.surface = QRectF(all.x, all.y, all.w, all.h);
	d.scaleX = from.w > 0 ? to.w / from.w : 1;
	d.scaleY = from.h > 0 ? to.h / from.h : 1;
	return d;
}

/* The window moved to a screen of another scale: the picture's place is
 * worked out in the screen's pixels, so it is worked out again now. Its size
 * in Qt's units has not changed, and a paused machine sends no frame, so
 * nothing else would ask for it before the next frame or resize. */
void PictureItem::itemChange(ItemChange change, const ItemChangeData &value)
{
	if (change == ItemDevicePixelRatioHasChanged) update();
	QQuickItem::itemChange(change, value);
}

QSGNode *PictureItem::updatePaintNode(QSGNode *old, UpdatePaintNodeData *)
{
	auto *node = static_cast<QSGSimpleTextureNode *>(old);
	/* not copied: the image is made over the picture's own pixels, which are
	 * never written again once handed over, and holds them until it and the
	 * texture made from it are gone (issue 776) */
	std::shared_ptr<const std::vector<uint32_t>> pixels;
	const bool fresh = source_ != nullptr && source_->picture().takeIfNewer(frame_.serial, frame_, pixels);
	if (fresh)
	{
		if (pixels != nullptr && frame_.width > 0 && frame_.height > 0
			&& pixels->size() == static_cast<size_t>(frame_.width) * static_cast<size_t>(frame_.height))
		{
			auto *held = new std::shared_ptr<const std::vector<uint32_t>>(std::move(pixels));
			image_ = QImage(reinterpret_cast<const uchar *>((*held)->data()), frame_.width, frame_.height, frame_.width * 4,
				QImage::Format_RGB32, [](void *p) { delete static_cast<std::shared_ptr<const std::vector<uint32_t>> *>(p); }, held);
		}
		else
		{
			image_ = QImage();
			frame_.width = frame_.height = 0;
		}
	}
	if (frame_.width <= 0 || frame_.height <= 0)
	{
		delete node;
		return nullptr;
	}
	/* the GUI's thread waits while this runs: its fit can be read */
	if (fresh || fitNew_)
	{
		/* told to the GUI's thread, the picture's size at 1x as it is fitted, its game padding with it */
		double nw = 0, nh = 0;
		fit_.surfaceSize(frame_.width, frame_.height, frame_.shownWidth, frame_.shownHeight, nw, nh);
		QMetaObject::invokeMethod(this, "sizeSeen", Qt::QueuedConnection, Q_ARG(int, static_cast<int>(nw + 0.5)),
			Q_ARG(int, static_cast<int>(nh + 0.5)), Q_ARG(int, frame_.width), Q_ARG(int, frame_.height));
		fitNew_ = false;
	}
	if (node == nullptr)
	{
		node = new QSGSimpleTextureNode;
		node->setOwnsTexture(true);
	}
	/* Where the picture goes is worked out in the screen's own pixels, and
	 * its edges put on them: on a screen scaled to 125% or 150%, a whole
	 * step of Qt's units is not a whole number of the screen's pixels, and
	 * integer scale gave game pixels of two widths in turn (chosen by the
	 * maintainer, 2026-12-15). The window's sizes, View > Window Size's 1x
	 * to 10x, stay in Qt's units (user-decided, 2026-12-15). The client
	 * padding is in Qt's units, so it is grown to the screen's pixels too. */
	const double ratio = window()->effectiveDevicePixelRatio() > 0 ? window()->effectiveDevicePixelRatio() : 1.0;
	vm::DisplayFit fit = fit_;
	fit.clientLeft = static_cast<int>(std::lround(fit_.clientLeft * ratio));
	fit.clientTop = static_cast<int>(std::lround(fit_.clientTop * ratio));
	fit.clientRight = static_cast<int>(std::lround(fit_.clientRight * ratio));
	fit.clientBottom = static_cast<int>(std::lround(fit_.clientBottom * ratio));
	const double areaW = width() * ratio, areaH = height() * ratio;
	/* a rectangle in the screen's pixels, its edges on the screen's pixels
	 * where the item lies, back in the item's units */
	const QPointF origin = mapToScene(QPointF(0, 0)) * ratio;
	auto onScreen = [&](const vm::DisplayFit::Rect &r) {
		const double left = std::round(origin.x() + r.x) - origin.x(), top = std::round(origin.y() + r.y) - origin.y();
		const double right = std::round(origin.x() + r.x + r.w) - origin.x(), bottom = std::round(origin.y() + r.y + r.h) - origin.y();
		return QRectF(left / ratio, top / ratio, (right - left) / ratio, (bottom - top) / ratio);
	};
	/* Chimera's prescaling: grown pixel by pixel by whole steps before it
	 * is drawn (and smoothed only from there) */
	int stepX = 1, stepY = 1;
	fit.prescaleSteps(frame_.width, frame_.height, frame_.shownWidth, frame_.shownHeight, areaW, areaH, smooth_, kLargestSide, stepX, stepY);
	/* Drawn sharp by a graphics card, the picture grown is the picture: each
	 * point drawn takes the texel it falls in, grown or not (the same pixels,
	 * measured on Direct3D 11 and OpenGL). So it is not grown, which cost a
	 * millisecond a frame and more (issue 568). Qt's software renderer
	 * samples otherwise and keeps the step */
	if (!smooth_ && window()->rendererInterface()->graphicsApi() != QSGRendererInterface::Software) stepX = stepY = 1;
	if (fresh || node->texture() == nullptr || stepX != stepX_ || stepY != stepY_)
	{
		/* shared with the texture, not copied: the next frame goes into a new image while the texture holds this one */
		QImage image = image_;
		if (stepX != 1 || stepY != 1) image = image.scaled(frame_.width * stepX, frame_.height * stepY, Qt::IgnoreAspectRatio, Qt::FastTransformation);
		node->setTexture(window()->createTextureFromImage(image));
		stepX_ = stepX;
		stepY_ = stepY;
		shown_++;
	}
	node->setFiltering(smooth_ ? QSGTexture::Linear : QSGTexture::Nearest);

	const vm::DisplayFit::Rect from = fit_.source(frame_.width, frame_.height);
	node->setSourceRect(QRectF(from.x * stepX, from.y * stepY, from.w * stepX, from.h * stepY));
	const QRectF shown = onScreen(fit.place(frame_.width, frame_.height, frame_.shownWidth, frame_.shownHeight, areaW, areaH));
	node->setRect(shown);
	/* told to the window's thread when it moves, for what is drawn over it */
	const QRectF surface = onScreen(fit.surface(frame_.width, frame_.height, frame_.shownWidth, frame_.shownHeight, areaW, areaH));
	const QRectF source(from.x, from.y, from.w, from.h);
	if (shown != saidShown_ || source != saidSource_ || surface != saidSurface_)
	{
		saidShown_ = shown;
		saidSource_ = source;
		saidSurface_ = surface;
		QMetaObject::invokeMethod(this, "placedAt", Qt::QueuedConnection, Q_ARG(QRectF, shown), Q_ARG(QRectF, source), Q_ARG(QRectF, surface));
	}
	return node;
}

} // namespace chimera::qt
