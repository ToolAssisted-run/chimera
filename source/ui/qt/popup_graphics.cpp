#include "popup_graphics.hpp"

#include <QEvent>
#include <QQuickWindow>

namespace chimera::qt {

bool PopupGraphics::isPopupWindow(const QWindow *window)
{
	const Qt::WindowType type = window->type();
	return type == Qt::Popup || type == Qt::ToolTip;
}

bool PopupGraphics::eventFilter(QObject *watched, QEvent *e)
{
	/* told as it is shown, before it draws: Qt reads both when the window
	 * is hidden, and then lets go of the scene, the device, the swap chain
	 * and the drawing thread */
	if (e->type() == QEvent::Show)
	{
		auto *window = qobject_cast<QQuickWindow *>(watched);
		if (window != nullptr && isPopupWindow(window) && (window->isPersistentGraphics() || window->isPersistentSceneGraph()))
		{
			window->setPersistentGraphics(false);
			window->setPersistentSceneGraph(false);
		}
	}
	return QObject::eventFilter(watched, e);
}

} // namespace chimera::qt
