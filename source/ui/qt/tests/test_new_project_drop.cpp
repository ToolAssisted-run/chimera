/* Files dropped on a slot of New Project's files page, all of them: each file
 * added builds the list of slots again, which took away the slot that got
 * the drop, so its loop over the files ended after the first (issue 425).
 * The window over the view model the program uses, with the synthetic core;
 * the drop is a real one, through Qt's test module. With a package that
 * needs a firmware file, its page too: a column's heading dragged makes it
 * narrower, and a name cut short is shown whole under the pointer (issue 706).
 *   test-new-project-drop <package> <game> <work folder> [<package with firmware>] */
#include <QGuiApplication>
#include <QMimeData>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>
#include <QUrl>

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

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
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
	}

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
