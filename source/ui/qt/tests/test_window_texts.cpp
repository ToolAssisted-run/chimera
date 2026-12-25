/* Windows whose texts are measured, in every language the window speaks,
 * over the view models the program uses, in the program's own style:
 * - Configure Hotkeys (issue 825): it opens wide enough for three whole
 *   columns of names and boxes (or as wide as the screen has room for), and
 *   at that width every tab's first three columns are whole in its view; in
 *   every tab, every action's name shows whole, with a small gap before its
 *   box, the names' column is as wide in every tab and the boxes are in
 *   line; the note at the end of the TAStudio tab is whole inside the tab;
 *   at its least width the Find row and the row of tips and buttons are
 *   whole inside the window, each button is as wide as its words, and each
 *   tip is whole, wrapped onto more lines when there is no room for it.
 * - Path Configuration's Special Commands (issue 827): every text is whole
 *   inside the window, and so is its OK button.
 * The widths come from the texts in the font in use, so these hold whatever
 * the system's font; what was measured is printed for each language. With
 * CHIMERA_TEST_PICTURES naming a folder, pictures of the windows in English
 * and German are saved there. Configure Hotkeys has the actions the
 * program gives it, read from the program's source.
 *   test-window-texts <source/ui/qt/main.cpp> */
#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScreen>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include "chimera/vm/branches_vm.hpp"
#include "chimera/vm/controls_vm.hpp"
#include "chimera/vm/customize_vm.hpp"
#include "chimera/vm/hotkeys_vm.hpp"
#include "chimera/vm/input_log.hpp"
#include "chimera/vm/paths_vm.hpp"
#include "chimera/vm/piano_roll_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "../file_places.hpp"
#include "../key_names.hpp"
#include "../portal_file_chooser.hpp"
#include "../qml_view_model.hpp"
#include "../translations.hpp"

using namespace chimera;
namespace fs = std::filesystem;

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

/* every shown item of a name under an item */
void findAll(QQuickItem *item, const QString &name, QList<QQuickItem *> &out)
{
	if (!item->isVisible()) return;
	if (item->objectName() == name) out.push_back(item);
	for (QQuickItem *child : item->childItems()) findAll(child, name, out);
}

/* every shown item of a kind under an item */
void findKind(QQuickItem *item, const char *kind, QList<QQuickItem *> &out)
{
	if (!item->isVisible()) return;
	if (item->inherits(kind)) out.push_back(item);
	for (QQuickItem *child : item->childItems()) findKind(child, kind, out);
}

QRectF inScene(QQuickItem *item) { return QRectF(item->mapToScene(QPointF(0, 0)), QSizeF(item->width(), item->height())); }

/* the window as drawn, saved for a person to look at, when CHIMERA_TEST_PICTURES names a folder */
void picture(QQuickWindow *window, const QString &name)
{
	const QString folder = qEnvironmentVariable("CHIMERA_TEST_PICTURES");
	if (!folder.isEmpty()) window->grabWindow().save(folder + QStringLiteral("/") + name + QStringLiteral(".png"));
}

/* the languages pictures are saved in */
bool pictured(const QString &language) { return language == QStringLiteral("en") || language == QStringLiteral("de"); }

/* the hotkeys the program gives Configure Hotkeys, by tab, as main.cpp adds
 * them: hotkeys.add("Tab", "Name", ...) and window("Tab", "Name", ...), the
 * branch slots' ("Save Branch " + n, 1 to 10) and the analog cell's */
std::vector<std::pair<std::string, std::string>> programHotkeys(const char *mainCpp)
{
	std::ifstream in(mainCpp);
	std::stringstream text;
	text << in.rdbuf();
	const std::string source = text.str();
	std::vector<std::pair<std::string, std::string>> out;
	const std::regex plain(R"re((?:hotkeys\.add|window)\("([^"]+)", "([^"]+)")re"), slots(R"re(hotkeys\.add\("([^"]+)", "([^"]+) " \+ n,)re"),
		analog(R"re(\{"(Analog [^"]+)", ")re");
	for (auto m = std::sregex_iterator(source.begin(), source.end(), plain); m != std::sregex_iterator(); ++m) out.emplace_back((*m)[1], (*m)[2]);
	for (auto m = std::sregex_iterator(source.begin(), source.end(), slots); m != std::sregex_iterator(); ++m)
		for (int slot = 1; slot <= 10; slot++) out.emplace_back((*m)[1], (*m)[2].str() + " " + std::to_string(slot));
	for (auto m = std::sregex_iterator(source.begin(), source.end(), analog); m != std::sregex_iterator(); ++m)
		out.emplace_back("TAStudio", (*m)[1]);
	return out;
}

/* the smallest gap between an action's name and its box Configure Hotkeys may leave */
constexpr qreal kGap = 4;
/* the room Configure Hotkeys leaves for a window's frame when the screen is narrower than it would open */
constexpr int kFrameRoom = 16;

/* Configure Hotkeys in one language: each tab in turn. How many tabs had a
 * name cut, a name against its box, boxes out of line or the note cut */
void hotkeys(QQmlApplicationEngine &engine, const QString &language, std::map<std::string, std::string> &widest)
{
	const int before = int(engine.rootObjects().size());
	engine.loadData("import QtQuick\nimport \"qrc:/chimera\"\nHotkeyConfig { hotkeys: hotkeysVm; keyNamer: namer; session: sessionVm }\n");
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(before));
	CHECK(window != nullptr);
	if (window == nullptr) return;
	window->show();
	CHECK(QTest::qWaitForWindowExposed(window));
	/* it opens wide enough for three whole columns, or as wide as the screen
	 * has room for when that is narrower, and never narrower than 783 or its
	 * least width (issue 825) */
	/* the room: the screen the window is on, or the desktop's available width when that is less */
	const int opened = window->width(),
	          screenRoom = std::min(window->screen()->geometry().width(), window->screen()->availableVirtualGeometry().width()) - kFrameRoom;
	const qreal three = window->property("threeColumnsWidth").toReal();
	QQuickItem *sideBar = window->findChild<QQuickItem *>(QStringLiteral("hotkeySideBar"));
	CHECK(sideBar != nullptr);
	const qreal sideBarRoom = sideBar != nullptr ? sideBar->implicitWidth() : 0;
	const int expected = std::max({window->minimumWidth(), 783, static_cast<int>(std::ceil(std::min<qreal>(three, screenRoom)))});
	if (std::abs(opened - expected) > 1)
		std::fprintf(stderr, "  %s: opens %d wide, not %d (three columns %.0f, the screen's room %d, at least %d)\n", qPrintable(language), opened,
		             expected, three, screenRoom, window->minimumWidth());
	CHECK(std::abs(opened - expected) <= 1);
	if (language == QStringLiteral("en")) picture(window, QStringLiteral("hotkeys-en-as-it-opens"));
	/* made as narrow as it goes for the rows' check below */
	window->resize(window->minimumWidth(), window->height());
	QTest::qWait(100);
	if (language == QStringLiteral("de") || language == QStringLiteral("ru")) picture(window, QStringLiteral("hotkeys-%1-least").arg(language));
	/* the Find row and the row of tips and buttons whole inside the window at
	 * its least width, and each button as wide as its words: in German they
	 * ran past its edge */
	int outside = 0, squeezed = 0;
	for (const char *rowName : {"hotkeyFindRow", "hotkeyButtonRow"})
	{
		QQuickItem *row = window->findChild<QQuickItem *>(QString::fromLatin1(rowName));
		CHECK(row != nullptr);
		if (row == nullptr) continue;
		for (QQuickItem *c : row->childItems())
		{
			if (!c->isVisible() || c->width() <= 0) continue;
			const QRectF r = inScene(c);
			const QString text = c->property("text").toString();
			if (r.left() < -0.5 || r.right() > window->width() + 0.5)
			{
				outside++;
				std::fprintf(stderr, "  %s: \"%s\" from x %.0f to %.0f, the window %d wide\n", qPrintable(language), qPrintable(text), r.left(),
				             r.right(), window->width());
			}
			const qreal words = c->property("implicitContentWidth").toReal(), room = c->property("availableWidth").toReal();
			if (c->inherits("QQuickButton") && words > room + 0.5)
			{
				squeezed++;
				std::fprintf(stderr, "  %s: the button \"%s\" has %.0f pixels for %.0f of words\n", qPrintable(language), qPrintable(text), room,
				             words);
			}
		}
	}
	/* the tips, wrapped when there is no room for them on one line: each whole, every line of it inside its label and the window */
	QList<QQuickItem *> tips;
	findAll(window->contentItem(), QStringLiteral("hotkeyTip"), tips);
	CHECK(tips.size() == 2);
	int cutTips = 0, tipLines = 0;
	for (QQuickItem *tip : tips)
	{
		const QRectF r = inScene(tip);
		const qreal w = tip->property("contentWidth").toReal(), h = tip->property("contentHeight").toReal();
		tipLines += tip->property("lineCount").toInt();
		if (w > tip->width() + 0.5 || h > tip->height() + 0.5 || tip->property("truncated").toBool() || r.left() < -0.5 ||
		    r.left() + w > window->width() + 0.5 || r.top() + h > window->height() + 0.5)
		{
			cutTips++;
			std::fprintf(stderr, "  %s: the tip \"%s\" is %.0fx%.0f of text in %.0fx%.0f at %.0f,%.0f, the window %dx%d\n", qPrintable(language),
			             qPrintable(tip->property("text").toString()), w, h, tip->width(), tip->height(), r.left(), r.top(), window->width(),
			             window->height());
		}
	}
	CHECK(cutTips == 0);
	CHECK(outside == 0);
	CHECK(squeezed == 0);
	{
		QQuickItem *findRow = window->findChild<QQuickItem *>(QStringLiteral("hotkeyFindRow"));
		QQuickItem *tipsFlow = window->findChild<QQuickItem *>(QStringLiteral("hotkeyTips"));
		QQuickItem *buttonRow = window->findChild<QQuickItem *>(QStringLiteral("hotkeyButtonRow"));
		if (findRow != nullptr && tipsFlow != nullptr && buttonRow != nullptr && tips.size() == 2)
		{
			/* what the bottom row's fixed things take: "Tips:", Auto Tab, the buttons and the spacing */
			qreal fixed = 0;
			int items = 0;
			for (QQuickItem *c : buttonRow->childItems())
				if (c->isVisible())
				{
					items++;
					if (c != tipsFlow) fixed += c->width();
				}
			fixed += 6 * (items - 1);
			std::printf("Configure Hotkeys, %s, at its least width %d: the Find row needs %.0f, the bottom row's fixed things %.0f and 240 for "
			            "the tips %.0f, the tips on one line %.0f more; the tips in %d lines\n",
			            qPrintable(language), window->minimumWidth(), findRow->implicitWidth() + 24, fixed + 24, fixed + 240 + 24,
			            tips[0]->implicitWidth() + 6 + tips[1]->implicitWidth(), tipLines);
		}
	}
	/* the window as wide as three columns need, as it opens on a screen wide
	 * enough: on the test's screen some languages need more than it has */
	window->resize(std::max(window->minimumWidth(), static_cast<int>(std::ceil(three))), window->height());
	QTest::qWait(100);
	QQuickItem *tabs = window->findChild<QQuickItem *>(QStringLiteral("hotkeyTabs"));
	CHECK(tabs != nullptr);
	if (tabs == nullptr) return;
	const int count = tabs->property("count").toInt();
	CHECK(count >= 5);
	std::string line;
	qreal firstColumn = -1;
	for (int tab = 0; tab < count; tab++)
	{
		tabs->setProperty("currentIndex", tab);
		QList<QQuickItem *> entries;
		QTest::qWaitFor([&] {
			entries.clear();
			findAll(window->contentItem(), QStringLiteral("hotkeyEntry"), entries);
			return !entries.isEmpty();
		}, 3000);
		QTest::qWait(30);
		entries.clear();
		findAll(window->contentItem(), QStringLiteral("hotkeyEntry"), entries);
		CHECK(!entries.isEmpty());
		int cut = 0, crowded = 0, unaligned = 0, hidden = 0;
		qreal widestName = 0, nameColumn = 0, boxAt = -1, right = 0;
		QString cutName;
		/* the tab's view, less its bars, and where its columns begin */
		QQuickItem *view = entries.front();
		while (view != nullptr && !view->inherits("QQuickScrollView")) view = view->parentItem();
		CHECK(view != nullptr);
		if (view == nullptr) continue;
		const qreal viewRight = inScene(view).left() + view->property("availableWidth").toReal();
		std::vector<qreal> columns;
		for (QQuickItem *entry : entries)
		{
			const qreal x = inScene(entry).left();
			if (std::none_of(columns.begin(), columns.end(), [&](qreal c) { return std::abs(c - x) < 0.5; })) columns.push_back(x);
		}
		std::sort(columns.begin(), columns.end());
		qreal thirdRight = -1;
		for (QQuickItem *entry : entries)
		{
			QList<QQuickItem *> names, boxes;
			findAll(entry, QStringLiteral("hotkeyName"), names);
			findAll(entry, QStringLiteral("bindingBox"), boxes);
			if (names.size() != 1 || boxes.isEmpty())
			{
				CHECK(names.size() == 1 && !boxes.isEmpty());
				continue;
			}
			QQuickItem *name = names.front();
			/* the box: the binding box's own outer item, the one the entry holds */
			QQuickItem *box = boxes.front();
			while (box->parentItem() != nullptr && box->parentItem() != entry) box = box->parentItem();
			const qreal need = name->implicitWidth(), has = name->width();
			const QRectF n = inScene(name), b = inScene(box), e = inScene(entry);
			widestName = std::max(widestName, need);
			nameColumn = std::max(nameColumn, has);
			right = std::max(right, b.right());
			if (need > has + 0.5)
			{
				cut++;
				if (cutName.isEmpty()) cutName = name->property("text").toString();
			}
			if (b.left() - (n.left() + need) < kGap - 0.01) crowded++;
			/* the first three columns whole in the tab's view, each name and each box */
			const auto column = std::find_if(columns.begin(), columns.end(), [&](qreal c) { return std::abs(c - e.left()) < 0.5; }) - columns.begin();
			if (column < 3 && (n.left() + need > viewRight + 0.5 || b.right() > viewRight + 0.5)) hidden++;
			if (column == 2) thirdRight = std::max(thirdRight, e.right());
			/* in line: every box the same way along from its entry's left edge */
			if (boxAt < 0) boxAt = b.left() - e.left();
			else if (std::abs(b.left() - e.left() - boxAt) > 0.5) unaligned++;
		}
		const QString tabName = QStringLiteral("tab %1").arg(tab);
		if (cut > 0)
			std::fprintf(stderr, "  %s, %s: %d names cut, \"%s\" among them (%.0f wide in %.0f)\n", qPrintable(language), qPrintable(tabName), cut,
			             qPrintable(cutName), widestName, nameColumn);
		if (crowded > 0) std::fprintf(stderr, "  %s, %s: %d names closer than %.0f pixels to their box\n", qPrintable(language), qPrintable(tabName), crowded, kGap);
		if (unaligned > 0) std::fprintf(stderr, "  %s, %s: %d boxes out of line\n", qPrintable(language), qPrintable(tabName), unaligned);
		if (hidden > 0)
			std::fprintf(stderr, "  %s, %s: %d names or boxes of the first three columns past the view's edge at %.0f, the window %d wide\n",
			             qPrintable(language), qPrintable(tabName), hidden, viewRight, window->width());
		CHECK(cut == 0);
		CHECK(crowded == 0);
		CHECK(unaligned == 0);
		CHECK(hidden == 0);
		/* one names' column for every tab, so the boxes stand in the same place in each */
		if (firstColumn < 0) firstColumn = nameColumn;
		else if (std::abs(nameColumn - firstColumn) > 0.5)
		{
			std::fprintf(stderr, "  %s, %s: names' column %.0f wide, the first tab's %.0f\n", qPrintable(language), qPrintable(tabName), nameColumn,
			             firstColumn);
			CHECK(std::abs(nameColumn - firstColumn) <= 0.5);
		}
		/* and three columns is what it opens for: no room left over past the third when it is as wide as they need, but
		 * the room kept for the bar down the tab's side, which a tab whose bar is not shown has to spare */
		if (thirdRight >= 0 && std::abs(window->width() - three) <= 1)
		{
			const bool tight = viewRight - thirdRight >= -1.5 && viewRight - thirdRight <= sideBarRoom + 1.5;
			if (!tight)
				std::fprintf(stderr, "  %s, %s: the third column ends at %.0f, the view at %.0f\n", qPrintable(language), qPrintable(tabName),
				             thirdRight, viewRight);
			CHECK(tight);
		}
		/* the note at the end of the TAStudio tab: whole inside the tab */
		QList<QQuickItem *> notes;
		findAll(window->contentItem(), QStringLiteral("hotkeyNote"), notes);
		if (!notes.isEmpty())
		{
			QQuickItem *note = notes.front();
			QQuickItem *page = note;
			while (page != nullptr && !page->inherits("QQuickScrollView")) page = page->parentItem();
			CHECK(page != nullptr);
			if (page != nullptr)
			{
				const QRectF r = inScene(note), p = inScene(page);
				const bool whole = r.bottom() <= p.bottom() + 0.5 && note->property("contentHeight").toReal() <= note->height() + 0.5;
				if (!whole)
					std::fprintf(stderr, "  %s: the TAStudio tab's note ends at y %.0f, the tab at %.0f\n", qPrintable(language), r.bottom(), p.bottom());
				CHECK(whole);
			}
			right = std::max(right, inScene(note).right());
		}
		if (pictured(language)) picture(window, QStringLiteral("hotkeys-%1-tab%2").arg(language).arg(tab));
		char said[96];
		std::snprintf(said, sizeof said, " %d:%.0f/%.0f%s", tab, widestName, nameColumn, right > window->width() ? "+" : "");
		line += said;
		const std::string key = "tab " + std::to_string(tab);
		char w[64];
		std::snprintf(w, sizeof w, "%.0f (%s)", widestName, qPrintable(language));
		if (widest.find(key) == widest.end() || std::stod(widest[key]) < widestName) widest[key] = w;
	}
	std::printf("Configure Hotkeys, %s, opens %d wide (three columns %.0f, the screen's room %d), shown %dx%d: by tab, the widest name / the "
	            "names' column%s\n",
	            qPrintable(language), opened, three, screenRoom, window->width(), window->height(), line.c_str());
	window->hide();
}

/* Path Configuration's Special Commands in one language: its texts and its OK button whole inside it */
void specialCommands(QQmlApplicationEngine &engine, const QString &language)
{
	const int before = int(engine.rootObjects().size());
	engine.loadData("import QtQuick\nimport \"qrc:/chimera\"\nPathsConfig { vm: pathsVm; session: sessionVm }\n");
	auto *paths = qobject_cast<QQuickWindow *>(engine.rootObjects().value(before));
	CHECK(paths != nullptr);
	if (paths == nullptr) return;
	auto *window = paths->findChild<QQuickWindow *>(QStringLiteral("specialCommandsWindow"));
	CHECK(window != nullptr);
	if (window == nullptr) return;
	window->show();
	CHECK(QTest::qWaitForWindowExposed(window));
	QTest::qWait(30);
	const QRectF inside(0, 0, window->width(), window->height());
	QList<QQuickItem *> labels, buttons;
	findKind(window->contentItem(), "QQuickLabel", labels);
	findKind(window->contentItem(), "QQuickButton", buttons);
	CHECK(labels.size() >= 9);
	CHECK(buttons.size() == 1);
	int cut = 0;
	for (QQuickItem *label : labels)
	{
		const QRectF r = inScene(label);
		const QRectF text(r.topLeft(), QSizeF(label->implicitWidth(), label->implicitHeight()));
		if (label->implicitWidth() > label->width() + 0.5 || !inside.contains(text.adjusted(0.5, 0.5, -0.5, -0.5)))
		{
			cut++;
			std::fprintf(stderr, "  %s: \"%s\" at %.0f,%.0f, %.0fx%.0f of text in %.0fx%.0f, the window %dx%d\n", qPrintable(language),
			             qPrintable(label->property("text").toString().left(40)), r.x(), r.y(), label->implicitWidth(), label->implicitHeight(),
			             r.width(), r.height(), window->width(), window->height());
		}
	}
	bool okWhole = false;
	if (!buttons.isEmpty()) okWhole = inside.contains(inScene(buttons.front()).adjusted(0.5, 0.5, -0.5, -0.5));
	if (pictured(language)) picture(window, QStringLiteral("special-commands-%1").arg(language));
	std::printf("Special Commands, %s: %dx%d, %lld texts, %d cut, OK %s\n", qPrintable(language), window->width(), window->height(),
	            static_cast<long long>(labels.size()), cut, okWhole ? "whole" : "not whole");
	CHECK(cut == 0);
	CHECK(okWhole);
	window->hide();
}

/* Check every tab and bottom action row of a tabbed settings window in one language:
 * tab buttons fit, bottom action buttons fit and are not squeezed, and every
 * visible control inside each tab's ScrollView stays within availableWidth
 * with no truncated/clipped text, both at initial open size and at minimum size */
void checkTabbedWindow(QQuickWindow *window, const QString &language, const char *windowName, const char *tabsName,
                       const char *tabPrefix, const char *buttonRowName, int tabCount, const char *checkLastObjectName)
{
	CHECK(window != nullptr);
	if (window == nullptr) return;
	window->show();
	CHECK(QTest::qWaitForWindowExposed(window));
	QTest::qWait(40);

	auto runChecks = [&](const char *phase) {
		const QRectF inside(0, 0, window->width(), window->height());
		QQuickItem *tabs = window->findChild<QQuickItem *>(QString::fromLatin1(tabsName));
		QQuickItem *buttonRow = window->findChild<QQuickItem *>(QString::fromLatin1(buttonRowName));
		CHECK(tabs != nullptr);
		CHECK(buttonRow != nullptr);
		if (tabs == nullptr || buttonRow == nullptr) return;

		/* Tab buttons: every tab fits inside the TabBar and window without squeezing */
		QList<QQuickItem *> tabButtons;
		findKind(tabs, "QQuickTabButton", tabButtons);
		CHECK(tabButtons.size() == tabCount);
		int tabCut = 0;
		for (QQuickItem *tb : tabButtons)
		{
			const QRectF r = inScene(tb);
			if (tb->implicitWidth() > tb->width() + 0.5 || !inside.contains(r.adjusted(0.5, 0.5, -0.5, -0.5)))
			{
				tabCut++;
				std::fprintf(stderr, "  %s (%s, %s): tab \"%s\" impl=%.0f at %.0f..%.0f (window %dx%d)\n", windowName, qPrintable(language), phase,
				             qPrintable(tb->property("text").toString()), tb->implicitWidth(), r.left(), r.right(), window->width(), window->height());
			}
		}
		CHECK(tabCut == 0);

		/* Bottom action buttons: wholly inside window and wide enough for their text */
		QList<QQuickItem *> rowButtons;
		findKind(buttonRow, "QQuickButton", rowButtons);
		CHECK(!rowButtons.isEmpty());
		int btnBad = 0;
		for (QQuickItem *b : rowButtons)
		{
			const QRectF r = inScene(b);
			const qreal words = b->property("implicitContentWidth").toReal(), room = b->property("availableWidth").toReal();
			if (!inside.contains(r.adjusted(0.5, 0.5, -0.5, -0.5)) || words > room + 0.5)
			{
				btnBad++;
				std::fprintf(stderr, "  %s (%s, %s): button \"%s\" at %.0f,%.0f %.0fx%.0f words=%.0f room=%.0f (window %dx%d)\n", windowName,
				             qPrintable(language), phase, qPrintable(b->property("text").toString()), r.x(), r.y(), r.width(), r.height(), words, room,
				             window->width(), window->height());
			}
		}
		CHECK(btnBad == 0);

		const qreal buttonTop = inScene(buttonRow).top();
		for (int tab = 0; tab < tabCount; tab++)
		{
			tabs->setProperty("currentIndex", tab);
			QQuickItem *page = window->findChild<QQuickItem *>(QStringLiteral("%1%2").arg(QString::fromLatin1(tabPrefix)).arg(tab));
			CHECK(page != nullptr);
			if (page == nullptr) continue;
			QTest::qWait(40);
			/* Page ScrollView ends cleanly above the bottom button row */
			const QRectF pageRect = inScene(page);
			const qreal viewRight = pageRect.left() + page->property("availableWidth").toReal();
			if (pageRect.bottom() > buttonTop + 0.5)
			{
				std::fprintf(stderr, "  %s (%s, %s) tab %d: page bottom %.0f overlaps buttons at %.0f\n", windowName, qPrintable(language), phase, tab,
				             pageRect.bottom(), buttonTop);
			}
			CHECK(pageRect.bottom() <= buttonTop + 0.5);

			auto checkItems = [&] {
				int clipped = 0;
				QList<QQuickItem *> texts;
				findKind(page, "QQuickText", texts);
				for (QQuickItem *t : texts)
				{
					/* CheckBox / RadioButton / Button / Label texts inside this tab page */
					if (t->width() <= 0 || t->height() <= 0) continue;
					const QRectF tr = inScene(t);
					const qreal cw = t->property("contentWidth").toReal(), ch = t->property("contentHeight").toReal();
					const bool trunc = t->property("truncated").toBool();
					if (trunc || cw > t->width() + 0.5 || ch > t->height() + 0.5 || tr.left() < pageRect.left() - 0.5 || tr.right() > viewRight + 0.5 ||
					    tr.left() + cw > window->width() + 0.5)
					{
						clipped++;
						std::fprintf(stderr, "  %s (%s, %s) tab %d: text \"%s\" trunc=%d content=%.0fx%.0f box=%.0fx%.0f at %.0f..%.0f viewRight=%.0f win=%dx%d\n",
						             windowName, qPrintable(language), phase, tab, qPrintable(t->property("text").toString().left(45)), int(trunc), cw, ch,
						             t->width(), t->height(), tr.left(), tr.right(), viewRight, window->width(), window->height());
					}
				}
				for (const char *kind : {"QQuickCheckBox", "QQuickRadioButton", "QQuickSpinBox", "QQuickGroupBox", "QQuickButton"})
				{
					QList<QQuickItem *> controls;
					findKind(page, kind, controls);
					for (QQuickItem *c : controls)
					{
						const QRectF cr = inScene(c);
						if (cr.left() < pageRect.left() - 0.5 || cr.right() > viewRight + 0.5)
						{
							clipped++;
							std::fprintf(stderr, "  %s (%s, %s) tab %d: %s \"%s\" at %.0f..%.0f outside %.0f..%.0f\n", windowName, qPrintable(language),
							             phase, tab, kind, qPrintable(c->property("text").toString().left(40)), cr.left(), cr.right(), pageRect.left(),
							             viewRight);
						}
					}
				}
				CHECK(clipped == 0);
			};
			checkItems();

			/* Scroll to bottom of the Flickable if scrollable, and check the last item reaches view */
			QQuickItem *flick = page->property("contentItem").value<QQuickItem *>();
			if (flick != nullptr)
			{
				const qreal ch = flick->property("contentHeight").toReal();
				const qreal vh = page->property("availableHeight").toReal();
				if (ch > vh + 1.0)
				{
					flick->setProperty("contentY", ch - vh);
					QTest::qWait(20);
					checkItems();
					flick->setProperty("contentY", 0.0);
				}
			}

			/* Verify last control on last tab is reachable and in bounds */
			if (tab == tabCount - 1 && checkLastObjectName != nullptr)
			{
				QQuickItem *last = window->findChild<QQuickItem *>(QString::fromLatin1(checkLastObjectName));
				CHECK(last != nullptr);
				if (last != nullptr && flick != nullptr)
				{
					const qreal ch = flick->property("contentHeight").toReal();
					const qreal vh = page->property("availableHeight").toReal();
					if (ch > vh + 1.0)
					{
						flick->setProperty("contentY", ch - vh);
						QTest::qWait(20);
					}
					const QRectF lr = inScene(last);
					CHECK(lr.bottom() <= pageRect.bottom() + 0.5 && lr.bottom() <= buttonTop + 0.5);
					if (language == QStringLiteral("en") && std::string(phase) == "open")
					{
						/* On the 1100x900 screen, English Misc opens tall enough without scrolling */
						CHECK(ch <= vh + 1.0);
					}
					flick->setProperty("contentY", 0.0);
				}
			}
		}
		tabs->setProperty("currentIndex", 0);
	};

	runChecks("open");
	if (pictured(language))
	{
		QQuickItem *tabs = window->findChild<QQuickItem *>(QString::fromLatin1(tabsName));
		if (tabs != nullptr) tabs->setProperty("currentIndex", tabCount - 1);
		QTest::qWait(30);
		picture(window, QStringLiteral("%1-%2-last-tab").arg(QString::fromLatin1(windowName)).arg(language));
		if (tabs != nullptr) tabs->setProperty("currentIndex", 0);
	}
	window->resize(window->minimumWidth(), window->minimumHeight());
	QTest::qWait(60);
	runChecks("min");
	window->hide();
}

void tastudioSettings(QQmlApplicationEngine &engine, const QString &language)
{
	const int before = int(engine.rootObjects().size());
	engine.loadData("import QtQuick\nimport \"qrc:/chimera\"\nTAStudioSettings { session: sessionVm; pianoRoll: rollVm; branches: branchesVm }\n");
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(before));
	checkTabbedWindow(window, language, "tastudio-settings", "tastudioSettingsTabs", "tastudioTab", "tastudioButtonRow", 5, "branchPreviewOsd");
	if (window == nullptr) return;

	auto *colors = window->findChild<QQuickWindow *>(QStringLiteral("tastudioColorsWindow"));
	CHECK(colors != nullptr);
	if (colors != nullptr)
	{
		colors->show();
		CHECK(QTest::qWaitForWindowExposed(colors));
		QTest::qWait(30);
		const QRectF inside(0, 0, colors->width(), colors->height());
		QList<QQuickItem *> labels, buttons;
		findKind(colors->contentItem(), "QQuickLabel", labels);
		findKind(colors->contentItem(), "QQuickButton", buttons);
		CHECK(labels.size() >= 12);
		CHECK(buttons.size() == 3);
		int cut = 0;
		for (QQuickItem *l : labels)
		{
			const QRectF r = inScene(l);
			if (l->implicitWidth() > l->width() + 0.5 || !inside.contains(r.adjusted(0.5, 0.5, -0.5, -0.5))) cut++;
		}
		for (QQuickItem *b : buttons)
		{
			const QRectF r = inScene(b);
			const qreal words = b->property("implicitContentWidth").toReal(), room = b->property("availableWidth").toReal();
			if (words > room + 0.5 || !inside.contains(r.adjusted(0.5, 0.5, -0.5, -0.5))) cut++;
		}
		CHECK(cut == 0);
		colors->hide();
	}
}

void customize(QQmlApplicationEngine &engine, const QString &language)
{
	const int before = int(engine.rootObjects().size());
	engine.loadData("import QtQuick\nimport \"qrc:/chimera\"\nCustomize { vm: customizeVm; session: sessionVm; hotkeys: hotkeysVm; controls: controlsVm }\n");
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(before));
	checkTabbedWindow(window, language, "customize", "customizeTabs", "customizeTab", "customizeButtonRow", 2, nullptr);
}

/* Controller Config fixture (issue 877): drives ControllerConfig.qml with real
 * core button/axis layouts and connected gamepads across every language without
 * requiring core packages. */
struct FixtureButton
{
	std::string button, shown, group, keys;
	bool column = true;
};
struct FixtureAxis
{
	std::string axis, group, value, positive, negative;
	double mult = 1.0, deadzone = 0.1;
	bool column = true;
};

class FixtureKeyRows : public vm::RowModel
{
public:
	std::vector<FixtureButton> items;
	int64_t rowCount() const override { return static_cast<int64_t>(items.size()); }
	int32_t columnCount() const override { return 8; }
	std::string columnName(int32_t c) const override
	{
		static const char *const names[] = {"button", "shown", "group", "keys", "packageKeys", "changed", "column", "hasColumn"};
		return c >= 0 && c < 8 ? names[c] : "";
	}
	vm::Value cell(int64_t row, int32_t c) const override
	{
		if (row < 0 || row >= rowCount()) return {};
		const FixtureButton &b = items[static_cast<size_t>(row)];
		switch (c)
		{
		case 0: return b.button;
		case 1: return b.shown;
		case 2: return b.group;
		case 3: return b.keys;
		case 4: return b.keys;
		case 5: return false;
		case 6: return b.column;
		case 7: return true;
		default: return {};
		}
	}
};

class FixtureAnalogRows : public vm::RowModel
{
public:
	std::vector<FixtureAxis> items;
	int64_t rowCount() const override { return static_cast<int64_t>(items.size()); }
	int32_t columnCount() const override { return 11; }
	std::string columnName(int32_t c) const override
	{
		static const char *const names[] = {"axis", "group", "value", "mult", "deadzone", "positive", "negative", "changed", "header", "column", "hasColumn"};
		return c >= 0 && c < 11 ? names[c] : "";
	}
	vm::Value cell(int64_t row, int32_t c) const override
	{
		if (row < 0 || row >= rowCount()) return {};
		const FixtureAxis &a = items[static_cast<size_t>(row)];
		switch (c)
		{
		case 0: return a.axis;
		case 1: return a.group;
		case 2: return a.value;
		case 3: return a.mult;
		case 4: return a.deadzone;
		case 5: return a.positive;
		case 6: return a.negative;
		case 7: return false;
		case 8: return std::string();
		case 9: return a.column;
		case 10: return true;
		default: return {};
		}
	}
};

class FixtureControlsVm : public vm::ViewModel
{
public:
	explicit FixtureControlsVm(vm::Dispatcher &d) : ViewModel("controls", d)
	{
		expose("title", "", title);
		expose("buttonGroups", "", buttonGroups);
		expose("axisGroups", "", axisGroups);
		expose("editing", "", editing);
		expose("columnsRoll", "", columnsRoll);
		expose("pictureShown", "", pictureShown);
		expose("autoTab", "", autoTab, true);
		expose("mouseSensitivityCopy", "", mouseSensitivityCopy, true);
		rows("buttons", "", keyRows);
		rows("autofire", "", keyRows);
		rows("analog", "", analogRows);
		for (const char *cmd : {"edit", "save", "cancel", "press", "special", "setAnalog", "caught", "flip", "unbind", "showColumn", "showColumns",
		                        "loadDefaults", "clear"})
			command(cmd, "", {}, [this, cmd](const vm::Args &, std::string &) -> vm::Value {
				if (std::string(cmd) == "edit") editing.set(true);
				else if (std::string(cmd) == "save" || std::string(cmd) == "cancel") editing.set(false);
				return false;
			});
	}

	void load(std::string t, std::string bGroups, std::string aGroups, std::vector<FixtureButton> btns, std::vector<FixtureAxis> axes,
	          int64_t pic = 0)
	{
		keyRows.items = std::move(btns);
		analogRows.items = std::move(axes);
		keyRows.reset.emit();
		analogRows.reset.emit();
		title.set(std::move(t));
		buttonGroups.set(std::move(bGroups));
		axisGroups.set(std::move(aGroups));
		pictureShown.set(pic);
	}

	vm::Property<std::string> title{"Controller Configuration"}, buttonGroups{"[]"}, axisGroups{"[]"};
	vm::Property<bool> editing{false}, autoTab{true};
	vm::Property<int64_t> columnsRoll{0}, pictureShown{0}, mouseSensitivityCopy{100};
	FixtureKeyRows keyRows;
	FixtureAnalogRows analogRows;
};

class FixtureSessionVm : public vm::ViewModel
{
public:
	explicit FixtureSessionVm(vm::Dispatcher &d) : ViewModel("session", d)
	{
		expose("padModels", "", padModels);
		expose("padLayouts", "", padLayouts);
		expose("padSwapped", "", padSwapped);
		expose("padFaces", "", padFaces);
		expose("caughtPad", "", caughtPad);
		for (const char *cmd : {"watchPads", "stopCatchPad", "catchPad", "catchAxis", "setPadSwap", "setPadLayout"})
			command(cmd, "", {}, [](const vm::Args &, std::string &) -> vm::Value { return {}; });
	}
	vm::Property<std::string> padModels{"[]"}, padLayouts{"{}"}, padSwapped{"[]"}, padFaces{""}, caughtPad{""};
};

void loadN64Fixture(FixtureControlsVm &ctrl, FixtureSessionVm &sess, bool withGamepad)
{
	std::vector<FixtureButton> btns;
	for (int p = 1; p <= 4; p++)
	{
		const std::string g = "Player " + std::to_string(p);
		const std::string px = "P" + std::to_string(p) + " ";
		for (const char *n : {"D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right", "C-Up", "C-Down", "C-Left", "C-Right", "A", "B", "Z", "Start", "L", "R"})
			btns.push_back({px + n, px + n, g, p == 1 ? "Z, X1 A" : ""});
	}
	btns.push_back({"Reset", "Reset", "Console", ""});
	btns.push_back({"Power", "Power", "Console", ""});
	std::vector<FixtureAxis> axes;
	for (int p = 1; p <= 4; p++)
	{
		const std::string g = "Player " + std::to_string(p);
		const std::string px = "P" + std::to_string(p) + " ";
		axes.push_back({px + "Gamepad X-Axis", g, p == 1 ? "X1 LeftThumbX Axis" : "", "", "", 1.0, 0.1});
		axes.push_back({px + "Gamepad Y-Axis", g, p == 1 ? "X1 LeftThumbY Axis" : "", "", "", -1.0, 0.1});
	}
	ctrl.load("Nintendo 64 Controller Configuration", R"(["Player 1","Player 2","Player 3","Player 4","Console"])",
	          R"(["Player 1","Player 2","Player 3","Player 4"])", std::move(btns), std::move(axes), 0);
	sess.padModels.set(withGamepad ? R"([{"pad":"X1","name":"Xbox 360 Controller","model":"xbox360","detected":"xbox"}])" : "[]");
}

/* Worst-case control names, tab counts, and row counts from auditing all 77 official cores */
void loadExtremeFixture(FixtureControlsVm &ctrl, FixtureSessionVm &sess, bool withGamepad)
{
	std::vector<FixtureButton> btns;
	btns.push_back({"P1 Expansion Hyper Shot 1 Jump", "P1 Expansion Hyper Shot 1 Jump", "Player 1", "X1 LeftThumbX Axis"});
	btns.push_back({"P1 Cheetah 125 Rotate Right", "P1 Cheetah 125 Rotate Right", "Player 1", "Space"});
	for (int i = 1; i <= 58; i++)
		btns.push_back({"P1 Key " + std::to_string(i), "P1 Key " + std::to_string(i), "Player 1", ""});
	for (int p = 2; p <= 12; p++)
	{
		const std::string g = "Player " + std::to_string(p);
		btns.push_back({"P" + std::to_string(p) + " A", "P" + std::to_string(p) + " A", g, ""});
	}
	btns.push_back({"Toggle Right Difficulty", "Toggle Right Difficulty", "Console", ""});

	std::vector<FixtureAxis> axes;
	axes.push_back({"P1 Turn Speed Frac.", "Player 1", "X1 RightTrigger Axis", "Right", "Left", 1.0, 0.1});
	axes.push_back({"P1 Stick Horizontal", "Player 1", "X1 LeftThumbX Axis", "", "", -1.0, 0.25});
	axes.push_back({"P1 Stick Altitude", "Player 1", "WMouse X", "", "", 1.5, 0.05});
	for (int i = 4; i <= 20; i++)
		axes.push_back({"P1 Axis " + std::to_string(i), "Player 1", "", "", "", 1.0, 0.1});
	for (int p = 2; p <= 4; p++)
		axes.push_back({"P" + std::to_string(p) + " Turn Speed Frac.", "Player " + std::to_string(p), "", "", "", 1.0, 0.1});
	axes.push_back({"Expansion Zapper X", "Console", "WMouse X", "", "", 1.0, 0.0});
	axes.push_back({"Expansion Zapper Y", "Console", "WMouse Y", "", "", 1.0, 0.0});

	ctrl.load("Extreme Controller Configuration",
	          R"(["Player 1","Player 2","Player 3","Player 4","Player 5","Player 6","Player 7","Player 8","Player 9","Player 10","Player 11","Player 12","Console"])",
	          R"(["Player 1","Player 2","Player 3","Player 4","Console"])", std::move(btns), std::move(axes), 0);
	sess.padModels.set(withGamepad ? R"([{"pad":"X1","name":"Xbox 360 Controller","model":"xbox360","detected":"xbox"}])" : "[]");
}

void checkControllerConfigWindow(QQuickWindow *window, const QString &language, const char *caseName, bool expectAnalogWholeAtOpen)
{
	CHECK(window != nullptr);
	if (window == nullptr) return;
	const int screenRoom = std::min(window->screen()->geometry().width(), window->screen()->availableVirtualGeometry().width()) - kFrameRoom;

	auto checkBottomAndTabs = [&](const char *phase) {
		const QRectF inside(0, 0, window->width(), window->height());
		QList<QQuickItem *> tabBars;
		findKind(window->contentItem(), "QQuickTabBar", tabBars);
		CHECK(!tabBars.isEmpty());
		if (!tabBars.isEmpty())
		{
			/* Top TabBar (Normal / Autofire / Analog Controls) */
			QQuickItem *kindsBar = tabBars.front();
			QList<QQuickItem *> tabs;
			findKind(kindsBar, "QQuickTabButton", tabs);
			CHECK(tabs.size() == 3);
			int tabBad = 0;
			const QRectF barRect = inScene(kindsBar);
			for (QQuickItem *tb : tabs)
			{
				const QRectF r = inScene(tb);
				if (tb->implicitWidth() > tb->width() + 0.5)
				{
					tabBad++;
					std::fprintf(stderr, "  controller (%s, %s, %s): kind tab \"%s\" impl=%.0f > width=%.0f\n", caseName, qPrintable(language),
					             phase, qPrintable(tb->property("text").toString()), tb->implicitWidth(), tb->width());
				}
				if (std::string(phase) == "open" && window->width() < screenRoom - 2 && r.right() > barRect.right() + 0.5)
				{
					tabBad++;
					std::fprintf(stderr, "  controller (%s, %s, %s): kind tab \"%s\" right=%.0f > barRight=%.0f (win=%d)\n", caseName,
					             qPrintable(language), phase, qPrintable(tb->property("text").toString()), r.right(), barRect.right(), window->width());
				}
			}
			CHECK(tabBad == 0);
		}

		/* Bottom row buttons (Misc..., Save, Cancel) and tips */
		QList<QQuickItem *> buttons;
		findKind(window->contentItem(), "QQuickButton", buttons);
		int bottomBad = 0;
		for (QQuickItem *b : buttons)
		{
			/* skip icon-only ToolButtons (e.g. BindingBox dropdown arrow) */
			if (b->property("text").toString().isEmpty()) continue;
			const QRectF r = inScene(b);
			const qreal words = b->property("implicitContentWidth").toReal(), room = b->property("availableWidth").toReal();
			/* Check every visible button in the window is wide enough for its words */
			if (words > room + 0.5)
			{
				bottomBad++;
				std::fprintf(stderr, "  controller (%s, %s, %s): button \"%s\" squeezed words=%.0f > room=%.0f\n", caseName, qPrintable(language),
				             phase, qPrintable(b->property("text").toString()), words, room);
			}
			/* Buttons outside ScrollViews (bottom bar, Show all, Hide all) must stay wholly inside window */
			QQuickItem *anc = b->parentItem();
			bool inScroll = false;
			while (anc != nullptr)
			{
				if (anc->inherits("QQuickScrollView")) { inScroll = true; break; }
				anc = anc->parentItem();
			}
			if (!inScroll && !inside.contains(r.adjusted(0.5, 0.5, -0.5, -0.5)))
			{
				bottomBad++;
				std::fprintf(stderr, "  controller (%s, %s, %s): button \"%s\" at %.0f,%.0f %.0fx%.0f outside window %dx%d\n", caseName,
				             qPrintable(language), phase, qPrintable(b->property("text").toString()), r.x(), r.y(), r.width(), r.height(),
				             window->width(), window->height());
			}
		}
		CHECK(bottomBad == 0);

		/* Tips in the bottom row must not overflow the window or truncate */
		QList<QQuickItem *> tips;
		findAll(window->contentItem(), QStringLiteral("controllerTip"), tips);
		int tipBad = 0;
		for (QQuickItem *tip : tips)
		{
			const QRectF r = inScene(tip);
			const qreal w = tip->property("contentWidth").toReal(), h = tip->property("contentHeight").toReal();
			if (w > tip->width() + 0.5 || h > tip->height() + 0.5 || tip->property("truncated").toBool() || r.left() < -0.5 ||
			    r.left() + w > window->width() + 0.5 || r.top() + h > window->height() + 0.5)
			{
				tipBad++;
				std::fprintf(stderr, "  controller (%s, %s, %s): tip \"%s\" content=%.0fx%.0f box=%.0fx%.0f at %.0f,%.0f win=%dx%d\n", caseName,
				             qPrintable(language), phase, qPrintable(tip->property("text").toString().left(40)), w, h, tip->width(), tip->height(),
				             r.left(), r.top(), window->width(), window->height());
			}
		}
		CHECK(tipBad == 0);
	};

	QList<QQuickItem *> allTabBars;
	findKind(window->contentItem(), "QQuickTabBar", allTabBars);
	CHECK(!allTabBars.isEmpty());
	if (allTabBars.isEmpty()) return;
	QQuickItem *kindsBar = allTabBars.front();

	/* Check Normal Controls (0) and Autofire Controls (1) */
	for (int k : {0, 1})
	{
		kindsBar->setProperty("currentIndex", k);
		QTest::qWait(50);
		QList<QQuickItem *> views;
		findKind(window->contentItem(), "QQuickScrollView", views);
		CHECK(!views.isEmpty());
		if (!views.isEmpty())
		{
			QQuickItem *panel = views.front();
			QList<QQuickItem *> labels;
			findKind(panel, "QQuickLabel", labels);
			CHECK(!labels.isEmpty());
			int keyLabelBad = 0;
			for (QQuickItem *l : labels)
			{
				if (l->property("truncated").toBool() || l->implicitWidth() > l->width() + 0.5)
				{
					keyLabelBad++;
					std::fprintf(stderr, "  controller (%s, %s) tab %d: key label \"%s\" truncated/cut impl=%.0f width=%.0f\n", caseName,
					             qPrintable(language), k, qPrintable(l->property("text").toString()), l->implicitWidth(), l->width());
				}
			}
			CHECK(keyLabelBad == 0);
			/* On the 60-button extreme fixture, multi-column Flow must scroll horizontally to reach the last column */
			if (k == 0 && std::string(caseName).rfind("extreme-", 0) == 0)
			{
				QQuickItem *flick = panel->property("contentItem").value<QQuickItem *>();
				const qreal cw = flick != nullptr ? flick->property("contentWidth").toReal() : 0;
				const qreal aw = panel->property("availableWidth").toReal();
				CHECK(cw > aw + 10.0);
				/* When 13 player tabs overflow, < and > scroll buttons must appear beside (never overlapping) groupTabs */
				QList<QQuickItem *> groupBars;
				findAll(window->contentItem(), QStringLiteral("controllerGroupTabs"), groupBars);
				CHECK(groupBars.size() == 1);
				if (!groupBars.isEmpty())
				{
					QQuickItem *gb = groupBars.front();
					const bool overflows = gb->property("contentWidth").toReal() > gb->width() + 1.0;
					QList<QQuickItem *> allBtns;
					findKind(window->contentItem(), "QQuickToolButton", allBtns);
					QQuickItem *prevBtn = nullptr, *nextBtn = nullptr;
					for (QQuickItem *tb : allBtns)
					{
						if (tb->property("text").toString() == QStringLiteral("<")) prevBtn = tb;
						if (tb->property("text").toString() == QStringLiteral(">")) nextBtn = tb;
					}
					if (std::string(caseName) == "extreme-pad") CHECK(overflows);
					if (overflows)
					{
						CHECK(prevBtn != nullptr && nextBtn != nullptr);
						if (prevBtn != nullptr && nextBtn != nullptr)
						{
							const QRectF gbr = inScene(gb), pr = inScene(prevBtn), nr = inScene(nextBtn);
							CHECK(pr.right() <= gbr.left() + 0.5 && gbr.right() <= nr.left() + 0.5);
						}
						/* Active tab 0 (Player 1) must start inside groupTabs, not clipped on the left,
						 * and every tab must be laid out in order rather than stacked unpositioned at x=0 */
						QList<QQuickItem *> gTabs;
						findKind(gb, "QQuickTabButton", gTabs);
						CHECK(!gTabs.isEmpty());
						if (!gTabs.isEmpty())
						{
							const bool aligned = QTest::qWaitFor([&] {
								return inScene(gTabs.front()).left() >= inScene(gb).left() - 0.5;
							}, 500);
							if (!aligned)
								std::fprintf(stderr, "  controller (%s, %s): group tab 0 left=%.1f < bar left=%.1f\n",
								             caseName, qPrintable(language), inScene(gTabs.front()).left(), inScene(gb).left());
							CHECK(aligned);
							int stacked = 0;
							for (int ti = 1; ti < gTabs.size(); ti++)
							{
								const qreal prevL = inScene(gTabs[ti - 1]).left(), curL = inScene(gTabs[ti]).left();
								if (curL <= prevL + 0.5)
								{
									stacked++;
									std::fprintf(stderr, "  controller (%s, %s): group tab %d \"%s\" left=%.1f <= prev tab %d left=%.1f\n",
									             caseName, qPrintable(language), ti, qPrintable(gTabs[ti]->property("text").toString()),
									             curL, ti - 1, prevL);
								}
							}
							CHECK(stacked == 0);
							/* Scrolling to the last tab and back to 0 must keep each active tab wholly inside groupTabs */
							const int lastIdx = int(gTabs.size()) - 1;
							gb->setProperty("currentIndex", lastIdx);
							const bool lastVisible = QTest::qWaitFor([&] {
								const QRectF b = inScene(gb), t = inScene(gTabs.back());
								return t.left() >= b.left() - 0.5 && t.right() <= b.right() + 0.5;
							}, 500);
							if (!lastVisible)
								std::fprintf(stderr, "  controller (%s, %s): last group tab %.1f..%.1f outside bar %.1f..%.1f\n",
								             caseName, qPrintable(language), inScene(gTabs.back()).left(), inScene(gTabs.back()).right(),
								             inScene(gb).left(), inScene(gb).right());
							CHECK(lastVisible);
							gb->setProperty("currentIndex", 0);
							const bool firstVisible = QTest::qWaitFor([&] {
								return inScene(gTabs.front()).left() >= inScene(gb).left() - 0.5;
							}, 500);
							if (!firstVisible)
								std::fprintf(stderr, "  controller (%s, %s): returned tab 0 left=%.1f < bar left=%.1f\n",
								             caseName, qPrintable(language), inScene(gTabs.front()).left(), inScene(gb).left());
							CHECK(firstVisible);
						}
					}
				}
				if (pictured(language)) picture(window, QStringLiteral("controller-%1-%2-normal").arg(QString::fromLatin1(caseName)).arg(language));
			}
		}
	}

	/* Check Analog Controls (2) — the exact bug reported in issue 877 */
	kindsBar->setProperty("currentIndex", 2);
	QTest::qWait(60);
	checkBottomAndTabs("open");

	auto checkAnalog = [&](const char *phase, bool mustFitWithoutScroll) {
		QList<QQuickItem *> views;
		findKind(window->contentItem(), "QQuickScrollView", views);
		CHECK(!views.isEmpty());
		if (views.isEmpty()) return;
		QQuickItem *panel = views.front();
		const QRectF panelRect = inScene(panel);
		const qreal availW = panel->property("availableWidth").toReal();
		const qreal viewRight = panelRect.left() + availW;
		QList<QQuickItem *> aButtons, aSliders, aLabels, aFields;
		findKind(panel, "QQuickButton", aButtons);
		findKind(panel, "QQuickSlider", aSliders);
		findKind(panel, "QQuickLabel", aLabels);
		findKind(panel, "QQuickTextField", aFields);
		CHECK(!aButtons.isEmpty());
		CHECK(!aSliders.isEmpty());
		CHECK(!aLabels.isEmpty());

		int analogBad = 0;
		qreal maxRight = 0;
		for (QQuickItem *b : aButtons)
		{
			if (b->property("text").toString().isEmpty()) continue;
			const QRectF r = inScene(b);
			maxRight = std::max(maxRight, r.right());
			const qreal words = b->property("implicitContentWidth").toReal(), room = b->property("availableWidth").toReal();
			if (words > room + 0.5)
			{
				analogBad++;
				std::fprintf(stderr, "  controller (%s, %s, %s): analog button \"%s\" squeezed words=%.0f > room=%.0f\n", caseName,
				             qPrintable(language), phase, qPrintable(b->property("text").toString()), words, room);
			}
			if (mustFitWithoutScroll && r.right() > viewRight + 0.5)
			{
				analogBad++;
				std::fprintf(stderr, "  controller (%s, %s, %s): analog button \"%s\" right=%.0f > viewRight=%.0f (win=%d)\n", caseName,
				             qPrintable(language), phase, qPrintable(b->property("text").toString()), r.right(), viewRight, window->width());
			}
		}
		for (QQuickItem *sl : aSliders)
		{
			const QRectF r = inScene(sl);
			maxRight = std::max(maxRight, r.right());
			if (r.width() < 119.5)
			{
				analogBad++;
				std::fprintf(stderr, "  controller (%s, %s, %s): analog slider crushed width=%.0f\n", caseName, qPrintable(language), phase, r.width());
			}
			if (mustFitWithoutScroll && r.right() > viewRight + 0.5)
			{
				analogBad++;
				std::fprintf(stderr, "  controller (%s, %s, %s): analog slider right=%.0f > viewRight=%.0f (win=%d)\n", caseName,
				             qPrintable(language), phase, r.right(), viewRight, window->width());
			}
		}
		for (QQuickItem *l : aLabels)
		{
			const QRectF r = inScene(l);
			maxRight = std::max(maxRight, r.right());
			if (l->property("truncated").toBool() || l->implicitWidth() > l->width() + 0.5)
			{
				analogBad++;
				std::fprintf(stderr, "  controller (%s, %s, %s): analog label \"%s\" cut impl=%.0f > width=%.0f\n", caseName, qPrintable(language),
				             phase, qPrintable(l->property("text").toString()), l->implicitWidth(), l->width());
			}
		}
		/* When wider than availableWidth (e.g. narrow screen or minimumWidth), ScrollView must offer horizontal scrolling to the whole right edge */
		if (maxRight > viewRight + 0.5)
		{
			QQuickItem *flick = panel->property("contentItem").value<QQuickItem *>();
			const qreal cw = flick != nullptr ? flick->property("contentWidth").toReal() : 0;
			const qreal needed = maxRight - panelRect.left();
			if (cw < needed - 1.0)
			{
				analogBad++;
				std::fprintf(stderr, "  controller (%s, %s, %s): analog overflows (need=%.0f > avail=%.0f) but contentWidth=%.0f cannot scroll to it\n",
				             caseName, qPrintable(language), phase, needed, availW, cw);
			}
		}
		CHECK(analogBad == 0);

		/* mouseSensitivity row under AnalogPanel must fit inside its Frame and window */
		QList<QQuickItem *> msList;
		findAll(window->contentItem(), QStringLiteral("mouseSensitivity"), msList);
		CHECK(msList.size() == 1);
		if (!msList.isEmpty())
		{
			QQuickItem *ms = msList.front();
			const QRectF mr = inScene(ms);
			const QQuickItem *row = ms->parentItem();
			const QRectF rr = row != nullptr ? inScene(const_cast<QQuickItem *>(row)) : QRectF();
			const bool ok = mr.right() <= panelRect.right() + 0.5 && mr.right() <= window->width() + 0.5 && rr.right() <= panelRect.right() + 0.5;
			if (!ok)
				std::fprintf(stderr, "  controller (%s, %s, %s): mouseSensitivity right=%.0f rowRight=%.0f > panelRight=%.0f\n", caseName,
				             qPrintable(language), phase, mr.right(), rr.right(), panelRect.right());
			CHECK(ok);
		}
	};

	const bool fitAtOpen = expectAnalogWholeAtOpen && window->width() < screenRoom - 2;
	checkAnalog("open", fitAtOpen);
	if (pictured(language)) picture(window, QStringLiteral("controller-%1-%2-analog").arg(QString::fromLatin1(caseName)).arg(language));

	/* Also check at minimumWidth x minimumHeight */
	window->resize(window->minimumWidth(), window->minimumHeight());
	QTest::qWait(60);
	checkBottomAndTabs("min");
	checkAnalog("min", false);
}

void controllerConfig(QQmlApplicationEngine &engine, FixtureControlsVm &fCtrl, FixtureSessionVm &fSess, const QString &language)
{
	/* 1. Real Main.qml lifecycle: created hidden with no core loaded, then N64 + Xbox 360 gamepad loaded, then shown */
	fCtrl.load("Controller Configuration", "[]", "[]", {}, {}, 0);
	fSess.padModels.set("[]");
	const int before = int(engine.rootObjects().size());
	engine.loadData("import QtQuick\nimport \"qrc:/chimera\"\nControllerConfig { controls: fControlsVm; keyNamer: namer; session: fSessionVm; visible: false }\n");
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(before));
	CHECK(window != nullptr);
	if (window == nullptr) return;
	loadN64Fixture(fCtrl, fSess, true);
	QCoreApplication::processEvents();
	window->show();
	CHECK(QTest::qWaitForWindowExposed(window));
	QTest::qWait(50);
	checkControllerConfigWindow(window, language, "n64-pad", language == QStringLiteral("en"));
	window->hide();

	/* 2. Extreme core shapes (13 tabs, 60 buttons, 20 axes, longest names across all 77 cores) in representative wide languages */
	static const QStringList kStressLangs = {QStringLiteral("en"), QStringLiteral("de"), QStringLiteral("el"),
	                                         QStringLiteral("ru"), QStringLiteral("fi"), QStringLiteral("ca"), QStringLiteral("vi")};
	if (kStressLangs.contains(language))
	{
		loadExtremeFixture(fCtrl, fSess, true);
		QCoreApplication::processEvents();
		window->show();
		CHECK(QTest::qWaitForWindowExposed(window));
		QTest::qWait(50);
		checkControllerConfigWindow(window, language, "extreme-pad", language == QStringLiteral("en"));
		window->hide();

		loadExtremeFixture(fCtrl, fSess, false);
		QCoreApplication::processEvents();
		window->show();
		CHECK(QTest::qWaitForWindowExposed(window));
		QTest::qWait(50);
		checkControllerConfigWindow(window, language, "extreme-nopad", language == QStringLiteral("en"));
		window->hide();
	}
}

} // namespace

int main(int argc, char **argv)
{
	/* a screen 1,100 pixels wide, not the offscreen platform's 800: Configure
	 * Hotkeys opens three columns wide on it in the languages whose names are
	 * short, English among them, and as wide as the screen has room for in
	 * the others, so both ways it opens are seen (issue 825). The file that
	 * says what the screen is like is written in the folder the test runs in
	 * and named without a folder: Qt cuts what a platform is given at each
	 * ':' and ';', so of a Windows path ("C:\...") the platform got "C", and
	 * the test ended there on Windows */
	const fs::path screenFile = "chimera-test-window-texts-" + std::to_string(QCoreApplication::applicationPid()) + ".json";
	if (qgetenv("QT_QPA_PLATFORM") == "offscreen")
	{
		std::ofstream(screenFile) << R"({"screens": [{"name": "wide", "x": 0, "y": 0, "width": 1100, "height": 900, "logicalDpi": 96, "dpr": 1}]})";
		std::error_code unseen;
		if (!fs::exists(screenFile, unseen))
		{
			std::fprintf(stderr, "could not write %s in the folder the test runs in\n", screenFile.string().c_str());
			return 2;
		}
		qputenv("QT_QPA_PLATFORM", QByteArray("offscreen:configfile=") + QByteArray::fromStdString(screenFile.string()));
	}
	QGuiApplication app(argc, argv);
	std::error_code gone;
	fs::remove(screenFile, gone);
	std::printf("the screen: %dx%d\n", app.primaryScreen()->availableVirtualGeometry().width(), app.primaryScreen()->availableVirtualGeometry().height());
	if (argc < 2)
	{
		std::fprintf(stderr, "usage: test-window-texts <source/ui/qt/main.cpp>\n");
		return 2;
	}
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	vm::HotkeysViewModel hotkeyVm(d);
	const auto actions = programHotkeys(argv[1]);
	std::map<std::string, int> tabs;
	for (const auto &[tab, name] : actions)
	{
		hotkeyVm.add(tab, name, "", [](bool) {});
		tabs[tab]++;
	}
	std::printf("%lld hotkeys read from the program's source:", static_cast<long long>(actions.size()));
	for (const auto &[tab, n] : tabs) std::printf(" %s %d", tab.c_str(), n);
	std::printf("\n");
	CHECK(actions.size() >= 100 && tabs.size() >= 5);
	vm::PathsViewModel pathVm(d);
	vm::PianoRollViewModel rollVm(d, inputs, session);
	vm::BranchesViewModel branchesVm(d, inputs, session, rollVm);
	vm::CustomizeViewModel customizeVm(d, session);
	vm::ControlsViewModel controlsVm(d, session, &rollVm);
	FixtureControlsVm fControlsVm(d);
	FixtureSessionVm fSessionVm(d);
	qt::QmlViewModel sessionQml(session), hotkeysQml(hotkeyVm), pathsQml(pathVm), rollQml(rollVm), branchesQml(branchesVm), customizeQml(customizeVm),
		controlsQml(controlsVm), fControlsQml(fControlsVm), fSessionQml(fSessionVm);
	qt::KeyNamer namer;
	qt::PortalFileChooser portalChooser;
	qt::FilePlaces filePlaces;

	const QStringList languages = qt::languages();
	std::printf("%lld languages\n", static_cast<long long>(languages.size()));
	CHECK(languages.size() >= 26);
	std::map<std::string, std::string> widest;
	for (const QString &language : languages)
	{
		CHECK(qt::useLanguage(app, language));
		/* an engine of its own for each language: the texts as a window opened in it has them */
		auto engine = std::make_unique<QQmlApplicationEngine>();
		engine->rootContext()->setContextProperty(QStringLiteral("portalChooser"), &portalChooser);
		engine->rootContext()->setContextProperty(QStringLiteral("filePlaces"), &filePlaces);
		engine->rootContext()->setContextProperty(QStringLiteral("sessionVm"), &sessionQml);
		engine->rootContext()->setContextProperty(QStringLiteral("hotkeysVm"), &hotkeysQml);
		engine->rootContext()->setContextProperty(QStringLiteral("pathsVm"), &pathsQml);
		engine->rootContext()->setContextProperty(QStringLiteral("rollVm"), &rollQml);
		engine->rootContext()->setContextProperty(QStringLiteral("branchesVm"), &branchesQml);
		engine->rootContext()->setContextProperty(QStringLiteral("customizeVm"), &customizeQml);
		engine->rootContext()->setContextProperty(QStringLiteral("controlsVm"), &controlsQml);
		engine->rootContext()->setContextProperty(QStringLiteral("fControlsVm"), &fControlsQml);
		engine->rootContext()->setContextProperty(QStringLiteral("fSessionVm"), &fSessionQml);
		engine->rootContext()->setContextProperty(QStringLiteral("namer"), &namer);
		hotkeys(*engine, language, widest);
		specialCommands(*engine, language);
		tastudioSettings(*engine, language);
		customize(*engine, language);
		controllerConfig(*engine, fControlsVm, fSessionVm, language);
		for (QObject *root : engine->rootObjects())
			if (auto *w = qobject_cast<QQuickWindow *>(root)) w->hide();
		engine.reset();
		QCoreApplication::processEvents();
	}
	for (const auto &[tab, w] : widest) std::printf("the widest name of %s in any language: %s\n", tab.c_str(), w.c_str());

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
