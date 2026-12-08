#include "shortcut_owners.hpp"

#include <algorithm>
#include <vector>

#include <QGuiApplication>
#include <QKeySequence>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>
#include <QWindow>

namespace chimera::qt {

namespace {

bool isAction(const QObject *o)
{
	return o->inherits("QQuickAction");
}

/* a window shortcut; one that works in every window is left alone */
bool isShortcut(const QObject *o)
{
	return o->inherits("QQuickShortcut") && o->property("context").toInt() != Qt::ApplicationShortcut;
}

/* the keys a shortcut's value names, read as Qt Quick reads them: text such
 * as "Ctrl+S", a standard key such as StandardKey.Copy (all the keys it
 * stands for), or a list of those */
void addKeys(const QVariant &v, QList<QKeySequence> &out)
{
	if (!v.isValid()) return;
	if (v.metaType() == QMetaType::fromType<QKeySequence>())
	{
		if (const QKeySequence k = v.value<QKeySequence>(); !k.isEmpty()) out << k;
		return;
	}
	if (v.metaType().id() == QMetaType::QString)
	{
		if (const QKeySequence k = QKeySequence::fromString(v.toString()); !k.isEmpty()) out << k;
		return;
	}
	bool number = false;
	const int standard = v.toInt(&number);
	if (number)
	{
		out << QKeySequence::keyBindings(static_cast<QKeySequence::StandardKey>(standard));
		return;
	}
	if (v.canConvert<QVariantList>())
		for (const QVariant &each : v.toList()) addKeys(each, out);
}

/* the window a shortcut is in, found as Qt Quick finds it: up through its
 * parents to an item's window, a popup's (a menu's) or a window itself */
QWindow *windowOf(QObject *o)
{
	for (; o != nullptr; o = o->parent())
	{
		if (o->isWindowType()) return static_cast<QWindow *>(o);
		if (auto *item = qobject_cast<QQuickItem *>(o))
		{
			if (item->window() != nullptr) return item->window();
		}
		else if (o->inherits("QQuickPopup"))
		{
			auto *at = o->property("parent").value<QQuickItem *>();
			if (at != nullptr && at->window() != nullptr) return at->window();
		}
	}
	return nullptr;
}

/* every Action and window Shortcut of every window */
std::vector<QObject *> allShortcuts()
{
	std::vector<QObject *> out;
	QSet<QObject *> seen;
	const QList<QWindow *> windows = QGuiApplication::allWindows();
	for (QWindow *w : windows)
	{
		/* a window made inside another (as Main.qml makes the tool windows) is reached through it */
		bool inner = false;
		for (QObject *p = w->parent(); p != nullptr && !inner; p = p->parent()) inner = p->isWindowType();
		if (inner) continue;
		for (QObject *o : w->findChildren<QObject *>())
			if ((isAction(o) || isShortcut(o)) && !seen.contains(o))
			{
				seen.insert(o);
				out.push_back(o);
			}
	}
	return out;
}

} // namespace

ShortcutOwners::ShortcutOwners(QObject *parent) : QObject(parent)
{
	connect(qGuiApp, &QGuiApplication::focusWindowChanged, this, [this] { update(); });
}

void ShortcutOwners::update()
{
	QWindow *focus = QGuiApplication::focusWindow();
	if (focus == nullptr) return;
	/* the window with the keyboard, the window that owns it, and so on up */
	std::vector<QWindow *> chain;
	for (QWindow *w = focus; w != nullptr; w = w->parent(QWindow::IncludeTransients)) chain.push_back(w);

	for (auto it = kept_.begin(); it != kept_.end();) it = it->second.object.isNull() ? kept_.erase(it) : std::next(it);

	struct Found
	{
		QObject *object;
		bool action;
		size_t rank; /* its window's place in the chain; chain.size() when not in it */
		QList<QKeySequence> keys;
	};
	std::vector<Found> found;
	for (QObject *o : allShortcuts())
	{
		const bool action = isAction(o);
		QList<QKeySequence> keys;
		addKeys(o->property(action ? "shortcut" : "sequence"), keys);
		if (!action) addKeys(o->property("sequences"), keys);
		if (const auto k = kept_.find(o); k != kept_.end())
		{
			/* given keys again by its window while they were off: those are its keys now */
			if (!keys.isEmpty()) kept_.erase(k);
			else
			{
				addKeys(k->second.sequence, keys);
				addKeys(k->second.sequences, keys);
			}
		}
		if (keys.isEmpty()) continue;
		const size_t rank = std::find(chain.begin(), chain.end(), windowOf(o)) - chain.begin();
		found.push_back({o, action, rank, keys});
	}

	/* each combination's nearest window in the chain */
	std::map<QKeySequence, size_t> nearest;
	for (const Found &f : found)
		for (const QKeySequence &k : f.keys)
			if (const auto n = nearest.find(k); n == nearest.end() || f.rank < n->second) nearest[k] = f.rank;

	for (const Found &f : found)
	{
		bool on = f.rank < chain.size();
		for (const QKeySequence &k : f.keys) on = on && nearest[k] == f.rank;
		const auto k = kept_.find(f.object);
		if (on && k != kept_.end())
		{
			const Kept back = k->second;
			kept_.erase(k);
			if (f.action) f.object->setProperty("shortcut", back.sequence);
			else
			{
				f.object->setProperty("sequences", back.sequences);
				f.object->setProperty("sequence", back.sequence);
			}
		}
		else if (!on && k == kept_.end())
		{
			if (f.action)
			{
				kept_[f.object] = {f.object, f.object->property("shortcut"), QVariant()};
				f.object->setProperty("shortcut", QVariant());
			}
			else
			{
				kept_[f.object] = {f.object, f.object->property("sequence"), f.object->property("sequences")};
				f.object->setProperty("sequence", QVariant());
				f.object->setProperty("sequences", QVariantList());
			}
		}
	}
}

} // namespace chimera::qt
