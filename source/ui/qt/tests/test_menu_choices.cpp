/* A menu's choice clicked while it is ticked stays ticked (issue 767): in
 * Config > Speed/Skip, 400% clicked while it was the speed left no speed
 * ticked. A checkable row turns its tick over when clicked, and as the speed
 * did not change, nothing ticked it again. The same was true of every menu
 * whose rows are one choice among a few (Key Priority, Language, Turbo/
 * Unthrottled Draws, and RAM Search's, RAM Watch's and the Hex Editor's
 * sizes, modes and previous values); those rows are ChoiceAction and
 * ChoiceEntry now.
 *
 * The program's own menus over the view models the program uses, in its
 * style: Speed/Skip (SpeedSkipMenu.qml, as the main window has it) and the
 * tool windows' choice menus. In each, the ticked row is clicked as a person
 * clicks it, the menu opened again, and the same row must be the one ticked;
 * then another row is clicked and must be the only one ticked. The Clock
 * Throttle row still turns the throttle off when clicked while ticked, as
 * Chimera's does (one throttle, or none). Then the window's QML is read: a
 * checkable menu row ticked by comparing with a value, written as a plain row
 * (an Action or a MenuItem) that neither ties its tick back to the choice nor
 * sets the choice from its tick, fails, so a choice row added later is made
 * the same way.
 *   test-menu-choices <folder of the window's QML> */
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include <cstdio>
#include <functional>

#include "chimera/vm/hex_editor_vm.hpp"
#include "chimera/vm/input_log.hpp"
#include "chimera/vm/ram_search_vm.hpp"
#include "chimera/vm/ram_watch_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "../menu_letters.hpp"
#include "../qml_view_model.hpp"

using namespace chimera;

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

/* the view models' work, into Qt's event loop, as the window has it */
class QtDispatcher : public vm::Dispatcher
{
public:
	explicit QtDispatcher(QObject *context) : context_(context) {}
	void post(std::function<void()> fn) override { QMetaObject::invokeMethod(context_, std::move(fn), Qt::QueuedConnection); }

private:
	QObject *context_;
};

QString textOf(QObject *o)
{
	return o->property("text").toString().remove('&');
}

/* the menu (or submenu) under an object with this title */
QObject *menuTitled(QObject *root, const QString &title)
{
	for (QObject *o : root->findChildren<QObject *>())
		if (o->inherits("QQuickMenu") && o->property("title").toString().remove('&') == title) return o;
	return nullptr;
}

/* the window whose menus are tried: a submenu's parent is looked for there */
QObject *g_window = nullptr;

QQuickItem *rowAt(QObject *menu, int i)
{
	QQuickItem *row = nullptr;
	QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, i));
	return row;
}

/* the menu with a row that opens this one, and that row */
QObject *parentOf(QObject *menu, QQuickItem **through)
{
	for (QObject *o : g_window->findChildren<QObject *>())
	{
		if (!o->inherits("QQuickMenu") || o == menu) continue;
		for (int i = 0; i < o->property("count").toInt(); i++)
			if (QQuickItem *row = rowAt(o, i); row != nullptr && row->property("subMenu").value<QObject *>() == menu)
			{
				*through = row;
				return o;
			}
	}
	return nullptr;
}

void clickAt(QQuickItem *row)
{
	const QPoint at = row->mapToScene(QPointF(row->width() / 2, row->height() / 2)).toPoint();
	QTest::mouseClick(row->window(), Qt::LeftButton, {}, at);
}

/* A click handed straight to the window the row is in, at the row's place
 * in that window. QTest's click goes through the system's queue, which
 * finds the window again by the point on the screen; on macOS's offscreen
 * platform (CI, run 48250338235) a click on a submenu's row, a window
 * opened from another menu's window, never reached it, though it landed
 * inside the submenu's window: no row there acted, while every row of a
 * menu opened alone did. This proves nothing of how a real Mac routes a
 * click to a submenu. */
void clickInWindow(QQuickItem *row)
{
	static ulong when = 1000000;
	QQuickWindow *w = row->window();
	const QPointF local = row->mapToScene(QPointF(row->width() / 2, row->height() / 2));
	const QPointF global = w->mapToGlobal(local);
	/* a second apart, so no two clicks make a double click */
	when += 1000;
	QMouseEvent press(QEvent::MouseButtonPress, local, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	press.setTimestamp(when);
	QCoreApplication::sendEvent(w, &press);
	when += 50;
	QMouseEvent release(QEvent::MouseButtonRelease, local, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
	release.setTimestamp(when);
	QCoreApplication::sendEvent(w, &release);
}

/* a menu opened as a person opens it: a submenu from its row in the menu above */
bool open(QObject *menu)
{
	if (menu->property("opened").toBool()) return true;
	QQuickItem *through = nullptr;
	if (QObject *above = parentOf(menu, &through))
	{
		if (!open(above)) return false;
		QTest::qWait(50);
		if (!menu->property("opened").toBool()) clickAt(through);
	}
	else
	{
		/* the pointer away from where the menus open: left on a submenu's
		 * row by the last click, it would open that submenu by itself */
		if (auto *w = qobject_cast<QQuickWindow *>(g_window)) QTest::mouseMove(w, QPoint(w->width() - 2, w->height() - 2));
		/* opened near the top left of the window it belongs to, with room on
		 * its right for its submenus, and not where the pointer is, which
		 * popup() would use and which differs from system to system */
		menu->setProperty("x", 8);
		menu->setProperty("y", 8);
		QMetaObject::invokeMethod(menu, "open");
	}
	const bool ok = QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 2000);
	if (!ok)
		std::fprintf(stderr, "  %s did not open (visible %d, opened %d)\n", qPrintable(menu->property("title").toString()),
			menu->property("visible").toBool(), menu->property("opened").toBool());
	return ok;
}

/* every menu of the window closed */
void closeAll()
{
	for (QObject *o : g_window->findChildren<QObject *>())
		if (o->inherits("QQuickMenu") && o->property("visible").toBool()) QMetaObject::invokeMethod(o, "close");
	(void)QTest::qWaitFor([&] {
		for (QObject *o : g_window->findChildren<QObject *>())
			if (o->inherits("QQuickMenu") && o->property("visible").toBool()) return false;
		return true;
	}, 2000);
}

/* the menu's checkable rows whose text starts so, in order */
QList<QQuickItem *> rows(QObject *menu, const QString &prefix)
{
	QList<QQuickItem *> out;
	const int count = menu->property("count").toInt();
	for (int i = 0; i < count; i++)
		if (QQuickItem *row = rowAt(menu, i); row != nullptr && row->property("checkable").toBool() && textOf(row).startsWith(prefix))
			out.push_back(row);
	return out;
}

/* a row by its text and its place among those rows: "main.1_in (row 2)".
 * Untranslated, rows can share a text, as Turbo/Unthrottled Draws' do */
QString label(QQuickItem *row, int i)
{
	return QStringLiteral("%1 (row %2)").arg(textOf(row)).arg(i);
}

/* each ticked row, opened afresh */
QStringList ticked(QObject *menu, const QString &prefix)
{
	QStringList out;
	if (!open(menu)) return {QStringLiteral("(the menu did not open)")};
	const QList<QQuickItem *> list = rows(menu, prefix);
	for (int i = 0; i < list.size(); i++)
		if (list[i]->property("checked").toBool()) out << label(list[i], i);
	closeAll();
	return out;
}

/* the row of this label clicked with the mouse, as a person clicks it; the
 * menu closes after it */
bool click(QObject *menu, const QString &prefix, const QString &which)
{
	if (!open(menu)) return false;
	QTest::qWait(50);
	QQuickItem *hit = nullptr;
	const QList<QQuickItem *> list = rows(menu, prefix);
	for (int i = 0; i < list.size(); i++)
		if (label(list[i], i) == which) hit = list[i];
	if (hit == nullptr || hit->window() == nullptr || !hit->isEnabled())
	{
		std::fprintf(stderr, "  no row \"%s\" to click (found %d, window %d, enabled %d)\n", qPrintable(which), hit != nullptr,
			hit != nullptr && hit->window() != nullptr, hit != nullptr && hit->isEnabled());
		closeAll();
		return false;
	}
	{
		/* where the click goes, on the screen: said, so a click that lands on
		 * another window's row can be seen in the log */
		const QRect g = hit->window()->geometry();
		const QPointF at = hit->mapToGlobal(QPointF(hit->width() / 2, hit->height() / 2));
		std::printf("    click %s at (%.0f, %.0f), its menu's window at %d,%d %dx%d\n", qPrintable(which), at.x(), at.y(), g.x(), g.y(), g.width(),
			g.height());
	}
	/* as a person clicks: the pointer brought onto the row, a moment for
	 * the menu, just opened, to settle, and then pressed (clickInWindow) */
	QTest::mouseMove(hit->window(), hit->mapToScene(QPointF(hit->width() / 2, hit->height() / 2)).toPoint());
	QTest::qWait(100);
	/* the click must reach the row: a click that does nothing would pass
	 * for a ticked row that stays ticked */
	QSignalSpy triggered(hit, SIGNAL(triggered()));
	clickInWindow(hit);
	(void)QTest::qWaitFor([&] { return !menu->property("visible").toBool(); }, 2000);
	closeAll();
	QTest::qWait(20);
	if (triggered.count() != 1) std::fprintf(stderr, "  the row \"%s\" was clicked and did not act (%d times)\n", qPrintable(which), int(triggered.count()));
	return triggered.count() == 1;
}

/* a menu of choices: the one ticked, clicked again, stays the one ticked;
 * another clicked becomes the only one ticked */
void choices(QObject *menu, const QString &what, const QString &prefix = QString())
{
	CHECK(menu != nullptr);
	if (menu == nullptr)
	{
		std::fprintf(stderr, "  %s: no such menu\n", qPrintable(what));
		return;
	}
	const QStringList before = ticked(menu, prefix);
	std::printf("%s: %s ticked\n", qPrintable(what), qPrintable(before.join(", ")));
	CHECK(before.size() == 1);
	if (before.size() != 1) return;
	for (int twice = 0; twice < 2; twice++)
	{
		CHECK(click(menu, prefix, before[0]));
		const QStringList again = ticked(menu, prefix);
		std::printf("  %s clicked again: %s ticked\n", qPrintable(before[0]), qPrintable(again.isEmpty() ? QStringLiteral("nothing") : again.join(", ")));
		CHECK(again == before);
	}
	/* another row, the first enabled one that is not ticked */
	open(menu);
	QString other;
	const QList<QQuickItem *> list = rows(menu, prefix);
	for (int i = 0; i < list.size(); i++)
		if (other.isEmpty() && list[i]->isEnabled() && !list[i]->property("checked").toBool()) other = label(list[i], i);
	closeAll();
	CHECK(!other.isEmpty());
	if (other.isEmpty()) return;
	CHECK(click(menu, prefix, other));
	const QStringList now = ticked(menu, prefix);
	std::printf("  %s clicked: %s ticked\n", qPrintable(other), qPrintable(now.join(", ")));
	CHECK(now == QStringList{other});
	/* and back to the first */
	CHECK(click(menu, prefix, before[0]));
	CHECK(ticked(menu, prefix) == before);
}

QQuickWindow *show(QQmlApplicationEngine &engine, const char *qml)
{
	const int before = int(engine.rootObjects().size());
	engine.loadData(qml);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(before));
	if (window == nullptr) return nullptr;
	window->show();
	if (!QTest::qWaitForWindowExposed(window)) return nullptr;
	window->requestActivate();
	(void)QTest::qWaitForWindowActive(window);
	return window;
}

/* The window's QML read for plain menu rows that are choices: an object (its
 * own text, not its children's) that is an Action, a MenuItem or a menu entry,
 * checkable, ticked by a comparison with ===, that neither ties its tick
 * back (Qt.binding, as Window Size's rows and ChoiceAction do) nor sets the
 * choice from its tick (= checked). Each is "file:line". */
QStringList plainChoiceRows(const QString &folder)
{
	QStringList found;
	const QRegularExpression rowType(QStringLiteral("^\\s*(delegate:\\s*)?(Action|MenuItem|MenuEntry|KeyedMenuEntry|ShortcutMenuEntry)\\s*\\{"));
	for (const QString &name : QDir(folder).entryList({QStringLiteral("*.qml")}, QDir::Files))
	{
		QFile f(folder + QLatin1Char('/') + name);
		if (!f.open(QIODevice::ReadOnly)) continue;
		const QString text = QString::fromUtf8(f.readAll());
		/* each object: where its "Type {" starts, and its own text */
		struct Open
		{
			int line;
			bool row;
			QString own, all;
		};
		QList<Open> stack;
		int line = 1;
		for (int i = 0; i < text.size(); i++)
		{
			const QChar c = text[i];
			if (c == QLatin1Char('\n')) line++;
			if (c == QLatin1Char('{'))
			{
				/* the line so far says what opens */
				const int start = text.lastIndexOf(QLatin1Char('\n'), i - 1) + 1;
				const QString head = text.mid(start, i - start + 1);
				stack.push_back({line, rowType.match(head).hasMatch(), QString(), QString()});
				continue;
			}
			if (c == QLatin1Char('}'))
			{
				if (stack.isEmpty()) continue;
				const Open o = stack.takeLast();
				/* its own lines say what it is; its handlers, inner objects, may
				 * tie the tick back, or set what is chosen from the tick itself
				 * (the throttles: one, or none) */
				if (o.row && o.own.contains(QStringLiteral("checkable: true")) &&
					QRegularExpression(QStringLiteral("checked:[^;\\n]*===")).match(o.own).hasMatch() && !o.all.contains(QStringLiteral("Qt.binding")) &&
					!QRegularExpression(QStringLiteral("=\\s*checked\\b")).match(o.all).hasMatch())
					found << QStringLiteral("%1:%2").arg(name).arg(o.line);
				if (!stack.isEmpty()) stack.last().all += o.all;
				continue;
			}
			if (!stack.isEmpty())
			{
				stack.last().own += c;
				stack.last().all += c;
			}
		}
	}
	return found;
}

} // namespace

int main(int argc, char **argv)
{
	if (argc < 2)
	{
		std::fprintf(stderr, "usage: test-menu-choices <folder of the window's QML>\n");
		return 2;
	}
	/* unbuffered: a run stopped for its time still shows what it printed */
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	const QString qmlFolder = QString::fromLocal8Bit(argv[1]);
	QGuiApplication app(argc, argv);
	/* the program's style, whose menus these are */
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	qt::MenuLetters menuLetters;
	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	vm::RamSearchViewModel search(d, session);
	vm::RamWatchViewModel watches(d, session);
	vm::HexEditorViewModel hex(d, session);
	qt::QmlViewModel sessionQml(session), searchQml(search), watchesQml(watches), hexQml(hex);

	QQmlApplicationEngine engine;
	engine.rootContext()->setContextProperty(QStringLiteral("menuLetters"), &menuLetters);
	engine.rootContext()->setContextProperty(QStringLiteral("sessionVm"), &sessionQml);
	engine.rootContext()->setContextProperty(QStringLiteral("searchVm"), &searchQml);
	engine.rootContext()->setContextProperty(QStringLiteral("watchesVm"), &watchesQml);
	engine.rootContext()->setContextProperty(QStringLiteral("hexVm"), &hexQml);

	/* Config > Speed/Skip, as the main window has it, at 400% (issue 767) */
	session.speedPercent.set(400);
	QTest::qWait(50);
	{
		QQuickWindow *window = show(engine, "import QtQuick\nimport QtQuick.Controls\nimport \"qrc:/chimera\"\n"
											"ApplicationWindow { width: 500; height: 600\n"
											"    property alias speedMenu: speedMenu\n"
											"    SpeedSkipMenu {\n        id: speedMenu\n        delegate: MenuEntry {}\n        session: sessionVm\n    }\n}\n");
		CHECK(window != nullptr);
		if (window != nullptr)
		{
			g_window = window;
			QObject *speed = window->property("speedMenu").value<QObject *>();
			CHECK(speed != nullptr);
			if (speed != nullptr)
			{
				CHECK(ticked(speed, QStringLiteral("main.speed_")) == QStringList{QStringLiteral("main.speed_400 (row 5)")});
				choices(speed, QStringLiteral("Speed/Skip's speeds"), QStringLiteral("main.speed_"));
				CHECK(session.speedPercent.get() == 400);
				choices(speed->findChild<QObject *>(QStringLiteral("fastDrawMenu")), QStringLiteral("Turbo/Unthrottled Draws"));
				std::printf("Turbo/Unthrottled Draws: 1 in %lld\n", static_cast<long long>(session.fastDrawOneIn.get()));
				CHECK(session.fastDrawOneIn.get() == 3);
				/* a throttle is one of three, or none: Clock Throttle clicked
				 * while ticked turns the clock off, as Chimera's does */
				CHECK(click(speed, QStringLiteral("main.clock_throttle"), QStringLiteral("main.clock_throttle (row 0)")));
				CHECK(session.throttle.get().empty());
				CHECK(ticked(speed, QStringLiteral("main.clock_throttle")).isEmpty());
				CHECK(click(speed, QStringLiteral("main.clock_throttle"), QStringLiteral("main.clock_throttle (row 0)")));
				CHECK(session.throttle.get() == "clock");
			}
			window->hide();
		}
	}

	/* the tool windows' menus of choices */
	struct Menus
	{
		const char *what, *qml;
		QStringList titles;
	};
	for (const Menus &w : {Menus{"RAM Search", "import QtQuick\nimport \"qrc:/chimera\"\nRamSearch { vm: searchVm }\n",
							   {QStringLiteral("ram_search.mode"), QStringLiteral("ram_search.size"), QStringLiteral("ram_search.display_type"),
								   QStringLiteral("ram_search.define_previous_value")}},
			 Menus{"RAM Watch", "import QtQuick\nimport \"qrc:/chimera\"\nRamWatch { vm: watchesVm }\n",
				 {QStringLiteral("ram_watch.define_previous_value"), QStringLiteral("ram_watch.on_double_clicking_a_watch")}},
			 Menus{"Hex Editor", "import QtQuick\nimport \"qrc:/chimera\"\nHexEditor { vm: hexVm }\n", {QStringLiteral("hex_editor.data_size")}}})
	{
		QQuickWindow *window = show(engine, w.qml);
		CHECK(window != nullptr);
		if (window == nullptr)
		{
			std::fprintf(stderr, "%s did not open\n", w.what);
			continue;
		}
		g_window = window;
		for (const QString &title : w.titles) choices(menuTitled(window, title), QStringLiteral("%1, %2").arg(QLatin1String(w.what), title));
		window->hide();
	}

	/* no plain row left that is a choice */
	const QStringList plain = plainChoiceRows(qmlFolder);
	for (const QString &at : plain) std::fprintf(stderr, "  a choice written as a plain checkable row, which a click unticks: %s\n", qPrintable(at));
	CHECK(plain.isEmpty());
	CHECK(QDir(qmlFolder).exists(QStringLiteral("Main.qml")));

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
