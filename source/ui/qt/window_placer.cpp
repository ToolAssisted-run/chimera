#include "window_placer.hpp"

#include <QGuiApplication>
#include <QScreen>

#include <vector>

#include "chimera/vm/tool_windows_vm.hpp"

namespace chimera::qt {

void WindowPlacer::keepOnScreen(QWindow *window)
{
	if (window == nullptr || window->windowStates() & (Qt::WindowMaximized | Qt::WindowFullScreen | Qt::WindowMinimized)) return;
	using Area = vm::ToolWindowsViewModel::Area;
	std::vector<Area> screens;
	for (const QScreen *s : QGuiApplication::screens())
	{
		const QRect r = s->availableGeometry();
		if (r.width() > 0 && r.height() > 0) screens.push_back({r.x(), r.y(), r.width(), r.height()});
	}
	/* the frame: the title bar and the edges, which the system draws around the window */
	const QMargins m = window->frameMargins();
	const QRect frame = window->frameGeometry();
	const Area to = vm::ToolWindowsViewModel::keptOnScreen({frame.x(), frame.y(), frame.width(), frame.height()}, screens);
	if (to == Area{frame.x(), frame.y(), frame.width(), frame.height()}) return;
	if (to.w != frame.width() || to.h != frame.height())
		window->resize(static_cast<int>(to.w) - m.left() - m.right(), static_cast<int>(to.h) - m.top() - m.bottom());
	window->setFramePosition(QPoint(static_cast<int>(to.x), static_cast<int>(to.y)));
}

void WindowPlacer::bringBack(QWindow *window) const
{
	if (window == nullptr) return;
	/* minimized, it comes back as it was before: show() alone leaves it minimized */
	if (window->windowStates() & Qt::WindowMinimized) window->setWindowStates(window->windowStates() & ~Qt::WindowMinimized);
	window->show();
	keepOnScreen(window);
	window->raise();
	window->requestActivate();
}

} // namespace chimera::qt
