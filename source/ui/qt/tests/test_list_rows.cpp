/* A list's rows end where its scroll bar begins (issue 724): the Core
 * Manager's list, where a person saw the row picked drawn under the bar, and
 * the Firmware window's, over the view models the program uses with the
 * synthetic core's packages installed, in the program's own style. The bar
 * is shown as it is when there are more rows than room (rows_and_bar.hpp).
 * The Firmware window opens with every column in view and no scroll bar
 * along the bottom, its lines' text ends where the lines do, and made small,
 * nothing of its rows is seen under either bar wherever it is scrolled,
 * in a light palette and in a dark one (issue 826).
 *   test-list-rows <package> <package with firmware> <work folder> */
#include <QGuiApplication>
#include <QImage>
#include <QPalette>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>

#include "chimera/vm/cores_vm.hpp"
#include "chimera/vm/firmware_vm.hpp"
#include "chimera/vm/picture.hpp"
#include "../file_places.hpp"
#include "../picture_files.hpp"
#include "../portal_file_chooser.hpp"
#include "../qml_view_model.hpp"
#include "../translations.hpp"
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

/* the window as drawn, saved for a person to look at, when CHIMERA_TEST_PICTURES names a folder */
void savePicture(QQuickWindow *window, const char *name)
{
	const QString folder = qEnvironmentVariable("CHIMERA_TEST_PICTURES");
	if (!folder.isEmpty()) window->grabWindow().save(folder + QStringLiteral("/") + QString::fromLatin1(name) + QStringLiteral(".png"));
}

/* a window of the program's, shown */
QQuickWindow *show(QQmlApplicationEngine &engine, const char *qml)
{
	const int before = int(engine.rootObjects().size());
	engine.loadData(qml);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(before));
	if (window != nullptr && !QTest::qWaitForWindowExposed(window)) return nullptr;
	return window;
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	if (argc < 4)
	{
		std::fprintf(stderr, "usage: test-list-rows <package> <package with firmware> <work folder>\n");
		return 2;
	}
	/* the program's style, whose scroll bar is there while there is more to scroll to */
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	/* the window's words in English, as a person reads them: the texts' own
	 * keys, longer, made the Firmware window wider than it opens (issue 826) */
	CHECK(qt::useLanguage(app, QStringLiteral("en")));
	const fs::path work = fs::absolute(argv[3]);
	std::error_code ec;
	fs::remove_all(work, ec);
	fs::create_directories(work / "Cores");
	for (int i = 1; i <= 2; i++) fs::copy_file(argv[i], work / "Cores" / fs::path(argv[i]).filename());

	QtDispatcher d(&app);
	vm::CoresViewModel cores(d);
	std::string error;
	cores.set("coresFolder", (work / "Cores").string(), error);
	vm::FirmwareViewModel firmware(d, cores);
	qt::QmlViewModel coresQml(cores), firmwareQml(firmware);
	vm::Picture picture;
	qt::PictureFiles pictureFiles(picture);

	QQmlApplicationEngine engine;
	qt::PortalFileChooser portalChooser;
	qt::FilePlaces filePlaces;
	engine.rootContext()->setContextProperty(QStringLiteral("portalChooser"), &portalChooser);
	engine.rootContext()->setContextProperty(QStringLiteral("filePlaces"), &filePlaces);
	engine.rootContext()->setContextProperty(QStringLiteral("localFiles"), &pictureFiles);
	engine.rootContext()->setContextProperty(QStringLiteral("coresVm"), &coresQml);
	engine.rootContext()->setContextProperty(QStringLiteral("firmwareVm"), &firmwareQml);

	/* the Core Manager: a row a core, the first picked as the window opens */
	QQuickWindow *manager = show(engine, "import QtQuick\nimport \"qrc:/chimera\"\nCores { vm: coresVm; visible: true }\n");
	CHECK(manager != nullptr);
	if (manager == nullptr) return 1;
	QQuickItem *coreList = manager->findChild<QQuickItem *>(QStringLiteral("coreList"));
	CHECK(coreList != nullptr);
	if (coreList == nullptr) return 1;
	CHECK(QTest::qWaitFor([&] { return coreList->property("count").toInt() == 2 && manager->property("picked").toString() != QString(); }, 5000));
	std::printf("the Core Manager: %d cores, \"%s\" picked\n", coreList->property("count").toInt(), qPrintable(manager->property("picked").toString()));
	CHECK(rows_and_bar::rowsUnderBar(coreList, "the Core Manager's list") == 0);

	/* the Firmware window: a line a declaration, the first picked */
	QQuickWindow *files = show(engine, "import QtQuick\nimport \"qrc:/chimera\"\nFirmwareConfig { vm: firmwareVm; visible: true }\n");
	CHECK(files != nullptr);
	if (files == nullptr) return 1;
	QQuickItem *lineList = files->findChild<QQuickItem *>(QStringLiteral("firmwareList"));
	CHECK(lineList != nullptr);
	if (lineList == nullptr) return 1;
	CHECK(QTest::qWaitFor([&] { return lineList->property("count").toInt() >= 1; }, 5000));
	firmware.picked.set(0);
	QCoreApplication::processEvents();
	std::printf("the Firmware window: %d lines\n", lineList->property("count").toInt());
	CHECK(rows_and_bar::rowsUnderBar(lineList, "the Firmware window's list") == 0);

	/* at the size it opens at, every column is in view with no scroll bar along
	 * the bottom; each line's last column ends where its line does, with the
	 * scroll bar down the side shown, and nothing is seen under that bar (issue 826) */
	QQuickItem *across = rows_and_bar::acrossOf(lineList), *down = rows_and_bar::barOf(lineList);
	QQuickItem *headings = files->findChild<QQuickItem *>(QStringLiteral("firmwareLineHeadings"));
	CHECK(across != nullptr && down != nullptr && headings != nullptr);
	if (across == nullptr || down == nullptr || headings == nullptr) return 1;
	const qreal columns = files->property("columnsWidth").toReal();
	std::printf("the Firmware window opens %dx%d (at least %d wide): columns %.0f wide, the list %.0f wide and %.0f with its bar down "
	            "the side; a bar along the bottom %s\n",
	            files->width(), files->height(), files->minimumWidth(), columns, lineList->width(), lineList->width() - down->width(), across->isVisible() ? "shown" : "not shown");
	savePicture(files, "firmware-as-it-opens");
	CHECK(!across->isVisible());
	CHECK(columns <= lineList->width() - down->width() + 0.5);
	CHECK(rows_and_bar::rowsUnderBar(lineList, "the Firmware window's lines, what they hold", true) == 0);
	CHECK(rows_and_bar::seenUnderBars(lineList, "the Firmware window's list, as it opens") == 0);

	/* made as small as it goes: the list scrolls both ways, its headings move with
	 * it, its last column and last row scroll out from under the bars, and nothing
	 * of the rows is seen under either bar wherever it is scrolled (issues 796, 826) */
	files->resize(files->minimumWidth(), files->minimumHeight());
	QTest::qWait(200);
	std::printf("the Firmware window made %dx%d: the list %.0fx%.0f, a bar along the bottom %s\n", files->width(), files->height(),
	            lineList->width(), lineList->height(), across->isVisible() ? "shown" : "not shown");
	CHECK(across->isVisible());
	/* a picture scrolled part way, sideways and down, with the bar down the side shown */
	down->setProperty("policy", 2); // ScrollBar.AlwaysOn
	lineList->setProperty("contentX", rows_and_bar::sidewaysRoom(lineList) / 2);
	QTest::qWait(50);
	savePicture(files, "firmware-small-scrolled");
	lineList->setProperty("contentX", 0.0);
	down->setProperty("policy", 0); // ScrollBar.AsNeeded
	QTest::qWait(50);
	CHECK(rows_and_bar::sideways(lineList, headings, "the Firmware window's list, small") == 0);
	CHECK(rows_and_bar::rowsUnderBar(lineList, "the Firmware window's lines, small, what they hold", true) == 0);
	CHECK(rows_and_bar::seenUnderBars(lineList, "the Firmware window's list, small") == 0);

	/* the same in a dark palette, as a dark theme on Windows gives (issue 826):
	 * what a bar shows still does not hang on the rows under it */
	QPalette dark;
	dark.setColor(QPalette::Window, QColor(0x2d, 0x2d, 0x2d));
	dark.setColor(QPalette::WindowText, QColor(0xf0, 0xf0, 0xf0));
	dark.setColor(QPalette::Base, QColor(0x1b, 0x1b, 0x1b));
	dark.setColor(QPalette::AlternateBase, QColor(0x26, 0x26, 0x26));
	dark.setColor(QPalette::Text, QColor(0xf0, 0xf0, 0xf0));
	dark.setColor(QPalette::Button, QColor(0x33, 0x33, 0x33));
	dark.setColor(QPalette::ButtonText, QColor(0xf0, 0xf0, 0xf0));
	dark.setColor(QPalette::Mid, QColor(0x5a, 0x5a, 0x5a));
	dark.setColor(QPalette::Dark, QColor(0x80, 0x80, 0x80));
	dark.setColor(QPalette::Highlight, QColor(0x2a, 0x6f, 0xc9));
	dark.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
	QGuiApplication::setPalette(dark);
	QQuickWindow *darkFiles = show(engine, "import QtQuick\nimport \"qrc:/chimera\"\nFirmwareConfig { vm: firmwareVm; visible: true }\n");
	CHECK(darkFiles != nullptr);
	if (darkFiles == nullptr) return 1;
	darkFiles->resize(darkFiles->minimumWidth(), darkFiles->minimumHeight());
	QTest::qWait(200);
	QQuickItem *darkList = darkFiles->findChild<QQuickItem *>(QStringLiteral("firmwareList"));
	CHECK(darkList != nullptr);
	if (darkList == nullptr) return 1;
	const QColor darkBack = darkList->property("underBars").value<QColor>();
	std::printf("in a dark palette: the window %s, its rows on %s\n", qPrintable(darkFiles->color().name()), qPrintable(darkBack.name()));
	CHECK(darkBack == dark.color(QPalette::Base));
	CHECK(rows_and_bar::seenUnderBars(darkList, "the Firmware window's list, small, in a dark palette") == 0);
	if (QQuickItem *darkDown = rows_and_bar::barOf(darkList); darkDown != nullptr)
	{
		darkDown->setProperty("policy", 2); // ScrollBar.AlwaysOn
		darkList->setProperty("contentX", rows_and_bar::sidewaysRoom(darkList) / 2);
		darkList->setProperty("contentY", 40.0);
		QTest::qWait(50);
		savePicture(darkFiles, "firmware-dark-small-scrolled");
	}

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
