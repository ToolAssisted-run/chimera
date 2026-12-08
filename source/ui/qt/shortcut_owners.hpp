#pragma once

#include <map>

#include <QObject>
#include <QPointer>
#include <QVariant>

namespace chimera::qt {

/* Which window's shortcut a key combination goes to (issue 754).
 *
 * Qt counts a window as active while any window it owns has the keyboard,
 * and the tool windows (TAStudio, the Lua Console, RAM Search, RAM Watch,
 * the Hex Editor) are owned by the main window. So with TAStudio in front,
 * the main window and every open tool window were all active, and Ctrl+S
 * matched the main window's Save Project, the Lua Console's Save Session and
 * RAM Watch's Save at once. Qt takes shortcuts that match together in turn,
 * one a press: the first Ctrl+S went to the Lua session, the next to the
 * project.
 *
 * The rule: a combination goes to the shortcut of the window that has the
 * keyboard. One that window has no shortcut for goes to the window that owns
 * it (the main window owns the tool windows; a menu or a dialog belongs to
 * the window it opened over), and so on up. Every other window's shortcut on
 * that combination waits: its keys are taken off while its window is not the
 * one, and given back when it is. A shortcut counts for its window whether it
 * is enabled or not, so RAM Search's greyed Save does not hand Ctrl+S to the
 * project. A window shortcut only (Action and Shortcut); an application
 * shortcut is left as it is.
 *
 * It looks again each time the keyboard moves to another window. A hidden
 * window's shortcuts are counted too, so a tool window shown while another
 * has the keyboard has its keys off already. */
class ShortcutOwners : public QObject
{
public:
	explicit ShortcutOwners(QObject *parent = nullptr);
	/* every window's shortcuts taken off or given back, for the window that
	 * has the keyboard now; nothing changes while no window has it */
	void update();

private:
	/* a shortcut's keys as its window gave them, kept while they are taken off */
	struct Kept
	{
		QPointer<QObject> object;
		QVariant sequence, sequences;
	};
	std::map<QObject *, Kept> kept_;
};

} // namespace chimera::qt
