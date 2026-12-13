#pragma once

#include <QObject>

class QWindow;

namespace chimera::qt {

/* A popup's own window, a menu's (issue 593) or a tooltip's over a menu's
 * row (issue 756), gives back what it draws with when it is hidden, and
 * makes it anew the next time it shows (issue 687). Qt makes that window
 * the first time the popup opens and keeps it, hidden, for the rest of the
 * session, and a hidden Qt Quick window keeps by default everything it
 * draws with: its graphics device (on Windows a Direct3D 11 device of its
 * own), its swap chain, its scene and the thread that draws it. So every
 * menu ever opened, in every window, held one of each until Chimera closed.
 * An application-wide event filter: a popup's window is told, as it is
 * shown, not to keep them (Qt's persistentGraphics and
 * persistentSceneGraph, which QML cannot reach). */
class PopupGraphics : public QObject
{
public:
	explicit PopupGraphics(QObject *parent = nullptr) : QObject(parent) {}
	/* a window of a popup of its own: a menu's or a tooltip's */
	static bool isPopupWindow(const QWindow *window);

protected:
	bool eventFilter(QObject *watched, QEvent *e) override;
};

} // namespace chimera::qt
