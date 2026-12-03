/* A list's rows end where its scroll bar begins (issue 724): the Core
 * Manager's list, where a person saw the row picked drawn under the bar, and
 * the Firmware window's, over the view models the program uses with the
 * synthetic core's packages installed, in the program's own style. The bar
 * is shown as it is when there are more rows than room (rows_and_bar.hpp).
 *   test-list-rows <package> <package with firmware> <work folder> */
#include <QGuiApplication>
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

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
