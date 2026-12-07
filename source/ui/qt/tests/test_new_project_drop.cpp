/* Files dropped on a slot of New Project's files page, all of them: each file
 * added builds the list of slots again, which took away the slot that got
 * the drop, so its loop over the files ended after the first (issue 425).
 * The window over the view model the program uses, with the synthetic core;
 * the drop is a real one, through Qt's test module. With a package that
 * needs a firmware file, its page too: a column's heading dragged makes it
 * narrower, and a name cut short is shown whole under the pointer (issue 706);
 * the headings end where the table does, whatever the columns' widths and with
 * its scroll bar shown (issue 723). The rows of both lists end where their
 * scroll bar begins (issue 724). The first page's line with the link for
 * issues is whole however narrow the window is (issue 737).
 *   test-new-project-drop <package> <game> <work folder> [<package with firmware>] */
#include <QGuiApplication>
#include <QMimeData>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStyleHints>
#include <QTest>
#include <QTranslator>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <fstream>
#include <string>

#include "chimera/vm/cores_vm.hpp"
#include "chimera/vm/input_log.hpp"
#include "chimera/vm/new_project_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "../file_places.hpp"
#include "../portal_file_chooser.hpp"
#include "../qml_view_model.hpp"
#include "rows_and_bar.hpp"

namespace fs = std::filesystem;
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

const char *const kWindow = R"(
import QtQuick
import "qrc:/chimera"
NewProject { vm: wizard; visible: true }
)";

/* the first item of a kind under an item */
QQuickItem *findKind(QQuickItem *item, const char *kind)
{
	if (QString::fromLatin1(item->metaObject()->className()).startsWith(QLatin1String(kind))) return item;
	for (QQuickItem *child : item->childItems())
		if (QQuickItem *found = findKind(child, kind)) return found;
	return nullptr;
}

/* the first item of a name under an item, through what each item draws (a Repeater's rows have no other parent) */
QQuickItem *findNamed(QQuickItem *item, const QString &name)
{
	if (item->objectName() == name) return item;
	for (QQuickItem *child : item->childItems())
		if (QQuickItem *found = findNamed(child, name)) return found;
	return nullptr;
}

/* where an item is seen to end on the right: its own edge, or the edge of an item around it that cuts
 * what it holds short there */
qreal seenRight(QQuickItem *item)
{
	qreal right = item->mapToScene(QPointF(item->width(), 0)).x();
	for (QQuickItem *up = item->parentItem(); up != nullptr; up = up->parentItem())
		if (up->clip()) right = std::min(right, up->mapToScene(QPointF(up->width(), 0)).x());
	return right;
}

/* a heading's right edge dragged this far, as a person drags it */
void dragEdge(QQuickWindow *window, QQuickItem *heading, int dx)
{
	QQuickItem *edge = findNamed(heading, QStringLiteral("columnEdge"));
	if (edge == nullptr) return;
	/* not taken for the second click of a double click */
	QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 50);
	const QPoint grab = edge->mapToScene(QPointF(edge->width() / 2, edge->height() / 2)).toPoint();
	QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, grab);
	QTest::mouseMove(window, grab + QPoint(dx / 2, 0));
	QTest::mouseMove(window, grab + QPoint(dx, 0));
	QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, grab + QPoint(dx, 0));
}

} // namespace

/* the window's words for the two texts the test reads: the note and the issues line, with their links */
class Words : public QTranslator
{
public:
	QString translate(const char *, const char *id, const char *, int) const override
	{
		/* the English texts, long enough to need a second line at the least width */
		if (QLatin1String(id) == QLatin1String("new_project.no_core_note"))
			return QStringLiteral("No core is installed. Download a core (a .chimeraCore file) from the list of cores at %1 and put it in the cores folder.");
		if (QLatin1String(id) == QLatin1String("new_project.please_submit_any_issues_and_feature"))
			return QStringLiteral("Please submit any issues and feature requests here: %1");
		return QString();
	}
	bool isEmpty() const override { return false; }
};

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	Words programWords;
	QCoreApplication::installTranslator(&programWords);
	if (argc < 4)
	{
		std::fprintf(stderr, "usage: test-new-project-drop <package> <game> <work folder>\n");
		return 2;
	}
	QQuickStyle::setStyle(QStringLiteral("Fusion"));
	const fs::path package = argv[1], game = argv[2], work = argv[3];
	std::error_code ec;
	fs::remove_all(work, ec);
	fs::create_directories(work / "Cores");
	fs::copy_file(package, work / "Cores" / package.filename());
	const bool firmwarePage = argc >= 5 && fs::file_size(argv[4], ec) > 0 && !ec;
	if (firmwarePage) fs::copy_file(argv[4], work / "Cores" / fs::path(argv[4]).filename());
	else std::printf("SKIP the firmware page: no package that needs a firmware file\n");
	QList<QUrl> dropped;
	for (const char *name : {"one.testrom", "two.testrom", "three.testrom"})
	{
		fs::copy_file(game, work / name);
		dropped.push_back(QUrl::fromLocalFile(QString::fromStdString((work / name).string())));
	}

	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	vm::CoresViewModel installed(d);
	std::string error;
	installed.set("coresFolder", (work / "Cores").string(), error);
	session.setFinders([&installed](const std::string &n, const std::string &h, std::string &note) { return installed.packageFor(n, h, note); },
		[&installed] { return installed.firmwareFolders(); });
	vm::NewProjectViewModel wizard(d, session, installed);
	qt::QmlViewModel wizardQml(wizard);

	QQmlApplicationEngine engine;
	qt::PortalFileChooser portalChooser;
	qt::FilePlaces filePlaces;
	engine.rootContext()->setContextProperty(QStringLiteral("portalChooser"), &portalChooser);
	engine.rootContext()->setContextProperty(QStringLiteral("filePlaces"), &filePlaces);
	engine.rootContext()->setContextProperty(QStringLiteral("wizard"), &wizardQml);
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(window));

	/* the line with the link for issues is whole, wrapped where the window is too narrow for it, at the
	 * window's first width and at its least (issue 737: cut short at the window's edge) */
	QQuickItem *issuesLink = findNamed(window->contentItem(), QStringLiteral("issuesLink"));
	CHECK(issuesLink != nullptr);
	if (issuesLink != nullptr)
	{
		const int first = window->width();
		for (const int w : {first, window->minimumWidth()})
		{
			window->setWidth(w);
			QTest::qWait(50);
			std::printf("the issues line at a window %d wide: %d lines, ends at %.0f\n", w, issuesLink->property("lineCount").toInt(),
				seenRight(issuesLink));
			CHECK(!issuesLink->property("truncated").toBool());
			CHECK(seenRight(issuesLink) <= window->width());
		}
		window->setWidth(first);
		QTest::qWait(50);
	}

	/* no core in the cores folder: a note says where cores come from, with the link to the list of
	 * cores, and its button makes the folder and gives it (issue 736); with a core there, no note */
	QQuickItem *noCore = findNamed(window->contentItem(), QStringLiteral("noCoreNote"));
	QQuickItem *noCoreText = findNamed(window->contentItem(), QStringLiteral("noCoreText"));
	CHECK(noCore != nullptr && noCoreText != nullptr);
	if (noCore != nullptr && noCoreText != nullptr)
	{
		CHECK(!noCore->isVisible());
		installed.set("coresFolder", (work / "NoCores").string(), error);
		CHECK(wizard.run("refresh", {}, error).has_value());
		CHECK(QTest::qWaitFor([&] { return noCore->isVisible(); }, 2000));
		window->setWidth(window->minimumWidth());
		QTest::qWait(50);
		const QString said = noCoreText->property("text").toString();
		std::printf("with no core: the note is %s, ends at %.0f in a window %d wide: \"%s\"\n", noCore->isVisible() ? "shown" : "not shown",
			seenRight(noCoreText), window->width(), qPrintable(said));
		CHECK(said.contains(QLatin1String("href=\"https://github.com/ToolAssisted-run/chimera#cores\"")));
		CHECK(!noCoreText->property("truncated").toBool() && seenRight(noCoreText) <= window->width());
		CHECK(!fs::exists(work / "NoCores"));
		const std::optional<vm::Value> folder = wizard.run("makeCoresFolder", {}, error);
		std::string made;
		CHECK(folder.has_value() && vm::fromValue(*folder, made) && made == (work / "NoCores").string() && fs::is_directory(made));
		installed.set("coresFolder", (work / "Cores").string(), error);
		CHECK(wizard.run("refresh", {}, error).has_value());
		CHECK(QTest::qWaitFor([&] { return !noCore->isVisible(); }, 2000));
		window->setWidth(620);
		QTest::qWait(50);
	}

	/* the synthetic core, and its files page: one slot, a list that takes drops */
	CHECK(wizard.run("chooseCore", {std::string("Synth")}, error).has_value());
	QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, 1));
	QQuickItem *drop = nullptr;
	CHECK(QTest::qWaitFor([&] { return (drop = findKind(window->contentItem(), "QQuickDropArea")) != nullptr && drop->isVisible(); }));
	if (drop == nullptr) return 1;
	const QPoint at = drop->mapToScene(QPointF(drop->width() / 2, drop->height() / 2)).toPoint();

	/* three files dragged in and let go, as the system hands them over */
	QMimeData mime;
	mime.setUrls(dropped);
	QDragEnterEvent enter(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
	QCoreApplication::sendEvent(window, &enter);
	QDragMoveEvent move(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
	QCoreApplication::sendEvent(window, &move);
	QDropEvent let(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
	QCoreApplication::sendEvent(window, &let);
	QCoreApplication::processEvents();

	/* every file is in the slot, in the order of their names, not the order the system handed them over (issue 658) */
	const vm::RowModel *slotList = nullptr;
	for (const auto &list : wizard.rowLists())
		if (list.name == "slots") slotList = list.model;
	CHECK(slotList != nullptr && slotList->rowCount() == 1);
	std::string files;
	if (slotList != nullptr && slotList->rowCount() == 1)
		for (int32_t c = 0; c < slotList->columnCount(); c++)
			if (slotList->columnName(c) == "files") files = std::get<std::string>(slotList->cell(0, c));
	CHECK(files == "one.testrom\nthree.testrom\ntwo.testrom");
	if (files != "one.testrom\nthree.testrom\ntwo.testrom") std::fprintf(stderr, "  files: [%s]\n", files.c_str());
	/* the slot's files, the one picked among them, end where the list's scroll bar begins (issue 724) */
	QQuickItem *slotFiles = findNamed(window->contentItem(), QStringLiteral("slotFiles"));
	CHECK(slotFiles != nullptr);
	if (slotFiles != nullptr) CHECK(rows_and_bar::rowsUnderBar(slotFiles, "the slot's files") == 0);

	/* the line at the bottom: a file of another kind than the slot takes is refused
	 * (issue 664), and a file that cannot be read is refused; both in the error colour
	 * (issue 620 had the first as information, when it was added and said) */
	QQuickItem *line = window->findChild<QQuickItem *>(QStringLiteral("wizardStatus"));
	CHECK(line != nullptr);
	if (line == nullptr) return 1;
	const QColor errorColor = window->property("errorColor").value<QColor>();
	CHECK(errorColor.isValid());
	std::ofstream(work / "notes.txt") << "not a game";
	const QVariantList notes{QStringLiteral("rom"), QString::fromStdString((work / "notes.txt").string())};
	QMetaObject::invokeMethod(window, "run", Q_ARG(QVariant, QStringLiteral("addFile")), Q_ARG(QVariant, notes));
	CHECK(QTest::qWaitFor([&] { return !line->property("text").toString().isEmpty(); }, 3000));
	CHECK(QTest::qWaitFor([&] { return line->property("color").value<QColor>() == errorColor; }, 3000));
	const QVariantList missing{QStringLiteral("rom"), QString::fromStdString((work / "missing.testrom").string())};
	QMetaObject::invokeMethod(window, "run", Q_ARG(QVariant, QStringLiteral("addFile")), Q_ARG(QVariant, missing));
	CHECK(QTest::qWaitFor([&] { return line->property("color").value<QColor>() == errorColor; }, 3000));

	/* the firmware page (issue 706): the expected file's column dragged narrower than its name, which is then
	 * shown whole under the pointer; wide enough again, nothing is said of it (this firmware has no description) */
	if (firmwarePage)
	{
		CHECK(wizard.run("chooseCore", {std::string("Synth Hashed")}, error).has_value());
		CHECK(wizard.run("addFile", {std::string("rom"), (work / "one.testrom").string()}, error).has_value());
		QMetaObject::invokeMethod(window, "showPage", Q_ARG(QVariant, 3));
		QQuickItem *list = window->findChild<QQuickItem *>(QStringLiteral("firmwareList"));
		CHECK(list != nullptr);
		if (list == nullptr) return 1;
		QQuickItem *row = nullptr;
		CHECK(QTest::qWaitFor([&] {
			if (!list->isVisible() || list->property("count").toInt() < 1) return false;
			QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, 0));
			return row != nullptr && row->width() > 0;
		}, 5000));
		QQuickItem *heading = findNamed(window->contentItem(), QStringLiteral("firmwareHeading1"));
		QQuickItem *edge = heading != nullptr ? findNamed(heading, QStringLiteral("columnEdge")) : nullptr;
		CHECK(heading != nullptr && edge != nullptr);
		if (row == nullptr || heading == nullptr || edge == nullptr) return 1;
		/* the headings, and the rows' list, end where the table does, inside its frame (issue 723): cut
		 * there when the columns are wider than the table (190, 130, 110 and 180 are wider than the
		 * window's 620 holds), the last column taking the rest when they are narrower; with the table's
		 * scroll bar shown too. Before, the headings' row was as wide as its columns and pushed the
		 * list as wide, both past the frame */
		QQuickItem *headings[4] = {};
		for (int i = 0; i < 4; i++) headings[i] = findNamed(window->contentItem(), QStringLiteral("firmwareHeading%1").arg(i));
		QQuickItem *lastHeading = headings[3];
		QQuickItem *frame = findNamed(window->contentItem(), QStringLiteral("firmwareTable"));
		CHECK(headings[0] != nullptr && headings[1] != nullptr && headings[2] != nullptr && lastHeading != nullptr && frame != nullptr);
		if (headings[0] == nullptr || headings[1] == nullptr || headings[2] == nullptr || lastHeading == nullptr || frame == nullptr) return 1;
		/* the headings' row placed again after a column's width changed (at the window's next frame) */
		auto laidOut = [&] {
			qreal at = 0;
			for (QQuickItem *h : headings)
			{
				if (std::abs(h->x() - at) > 0.5) return false;
				at += h->width();
			}
			return true;
		};
		auto sameEdge = [&](const char *when) {
			CHECK(QTest::qWaitFor(laidOut, 3000));
			/* inside the frame's line, a pixel wide */
			const qreal table = frame->mapToScene(QPointF(frame->width() - 1, 0)).x();
			const qreal headingsEnd = seenRight(lastHeading), rowsEnd = seenRight(list);
			std::printf("%s: the headings end at x %.1f, the rows at %.1f, the table at %.1f\n", when, headingsEnd, rowsEnd, table);
			return std::abs(headingsEnd - table) < 0.5 && std::abs(rowsEnd - table) < 0.5;
		};
		CHECK(sameEdge("the columns as they start"));
		/* the cell of the expected file: the row's second, where its heading is */
		auto cellCentre = [&] {
			const QPointF left = heading->mapToScene(QPointF(0, 0));
			return QPoint(int(left.x() + heading->width() / 2), int(row->mapToScene(QPointF(0, row->height() / 2)).y()));
		};
		const qreal before = heading->width();
		QTest::mouseMove(window, cellCentre());
		CHECK(QTest::qWaitFor([&] { return row->property("hoveredColumn").toInt() == 1; }, 3000));
		CHECK(row->property("tip").toString().isEmpty());
		const QPoint grab = edge->mapToScene(QPointF(edge->width() / 2, edge->height() / 2)).toPoint();
		QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, grab);
		QTest::mouseMove(window, grab - QPoint(60, 0));
		QTest::mouseMove(window, grab - QPoint(int(before) - 30, 0));
		QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, grab - QPoint(int(before) - 30, 0));
		std::printf("the expected file's column: %.0f wide, then %.0f\n", before, heading->width());
		CHECK(heading->width() < 40 && heading->width() >= 24);
		CHECK(sameEdge("the expected file's column narrowed"));
		QTest::mouseMove(window, cellCentre());
		CHECK(QTest::qWaitFor([&] { return row->property("tip").toString() == QStringLiteral("logo.bin"); }, 3000));
		if (row->property("tip").toString() != QStringLiteral("logo.bin"))
			std::fprintf(stderr, "  tip: [%s], column %d\n", qPrintable(row->property("tip").toString()), row->property("hoveredColumn").toInt());
		/* the name's own column, where the name fits: nothing to say */
		QQuickItem *firstHeading = findNamed(window->contentItem(), QStringLiteral("firmwareHeading0"));
		CHECK(firstHeading != nullptr);
		if (firstHeading == nullptr) return 1;
		const QPointF first = firstHeading->mapToScene(QPointF(20, 0));
		QTest::mouseMove(window, QPoint(int(first.x()), cellCentre().y()));
		CHECK(QTest::qWaitFor([&] { return row->property("hoveredColumn").toInt() == 0; }, 3000) && row->property("tip").toString().isEmpty());
		/* the first column dragged 300 wider: the columns go past the table, the headings stop with it */
		dragEdge(window, firstHeading, 300);
		std::printf("the first column: %.0f wide\n", firstHeading->width());
		CHECK(firstHeading->width() > 400);
		CHECK(sameEdge("the first column widened"));
		/* the table's scroll bar shown, as it is when the files are more than the room */
		QQuickItem *bar = nullptr;
		for (QQuickItem *child : list->childItems())
			if (child->inherits("QQuickScrollBar")) bar = child;
		CHECK(bar != nullptr);
		if (bar == nullptr) return 1;
		bar->setProperty("policy", 2); // ScrollBar.AlwaysOn
		CHECK(QTest::qWaitFor([&] { return bar->isVisible(); }, 3000));
		CHECK(sameEdge("the first column widened, the scroll bar shown"));
		dragEdge(window, firstHeading, -400);
		std::printf("the first column: %.0f wide\n", firstHeading->width());
		CHECK(firstHeading->width() < 100);
		CHECK(sameEdge("the first column narrowed, the scroll bar shown"));
		/* the rows, the one picked among them, end where the scroll bar begins, cells and all (issue 724) */
		window->setProperty("firmwarePicked", 0);
		CHECK(rows_and_bar::rowsUnderBar(list, "the firmware list", true) == 0);
	}

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
