#pragma once
/* A tool window brought back to the person, however it was lost (issue 704):
 * shown, no longer minimized, moved whole onto a screen, over the other
 * windows and taking the keys. Where it goes is the view model's rule
 * (ToolWindowsViewModel::keptOnScreen); this asks the screens and moves it. */

#include <QObject>
#include <QWindow>

namespace chimera::qt {

class WindowPlacer : public QObject
{
	Q_OBJECT
public:
	explicit WindowPlacer(QObject *parent = nullptr) : QObject(parent) {}
	/* shown, restored from minimized (to the state it had before: maximized
	 * stays maximized), on a screen, raised and active */
	Q_INVOKABLE void bringBack(QWindow *window) const;
	/* only moved whole onto a screen, its free area, while it is a plain
	 * window (not maximized, not full screen) */
	static void keepOnScreen(QWindow *window);
};

} // namespace chimera::qt
