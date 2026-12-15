/* Help > Export Core Log...'s questions (CoreLog.qml): after what the log is,
 * its file is offered in the open core's own folder of Output, made as the
 * dialog opens, where a core's other files go (issue 722; before, it was
 * Config > Paths' Debug Logs folder); with no core open, in the Output folder
 * itself. Saved there, the log is kept in that file; cancelled, a folder made
 * for the dialog goes again, and one there before stays (2026-12-15). The questions over the
 * view models the program uses; the folder and the name are read from the
 * file dialog the window gives them to, which is the system's on Windows and
 * macOS, and on Linux also from Chimera's own chooser, which shows them. The
 * session is told its core as a session that opens one tells it.
 *   test-core-log <work folder> */
#include <QFileInfo>
#include <QGuiApplication>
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
#include <string>

#include "chimera/vm/input_log.hpp"
#include "chimera/vm/paths_vm.hpp"
#include "chimera/vm/picture.hpp"
#include "chimera/vm/session_vm.hpp"
#include "../file_places.hpp"
#include "../picture_files.hpp"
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
import QtQuick.Controls
import "qrc:/chimera"
ApplicationWindow {
    width: 700; height: 520; visible: true
    CoreLog { objectName: "coreLog"; session: sessionVm; paths: pathsVm }
}
)";

QString path(const fs::path &p) { return QString::fromStdString(p.lexically_normal().generic_string()); }

/* Export Core Log asked for and its first question answered OK: the file dialog,
 * once it is open (nullptr when it did not open), and the folder it starts in and
 * the name it offers, as the window gave them to it. On Windows and macOS it shows
 * the system's dialog; elsewhere Chimera's own chooser, which must show them too */
QObject *askedWhere(QQuickWindow *window, QUrl &folder, QString &name)
{
	QObject *log = window->findChild<QObject *>(QStringLiteral("coreLog"));
	QObject *about = window->findChild<QObject *>(QStringLiteral("coreLogAboutDialog"));
	QObject *file = window->findChild<QObject *>(QStringLiteral("coreLogFileDialog"));
	CHECK(log != nullptr && about != nullptr && file != nullptr);
	if (log == nullptr || about == nullptr || file == nullptr) return nullptr;
	QMetaObject::invokeMethod(log, "ask");
	CHECK(QTest::qWaitFor([&] { return about->property("opened").toBool(); }, 3000));
	QMetaObject::invokeMethod(about, "accept");
	CHECK(QTest::qWaitFor([&] { return file->property("shown").toBool(); }, 3000));
	if (!file->property("shown").toBool()) return nullptr;
	folder = file->property("currentFolder").toUrl();
	const QString offered = file->property("selectedFile").toUrl().toLocalFile();
	name = QFileInfo(offered).fileName();
	CHECK(path(QFileInfo(offered).absolutePath().toStdString()) == path(folder.toLocalFile().toStdString()));
	if (!file->property("usesSystem").toBool())
	{
		QObject *chooser = nullptr;
		CHECK(QTest::qWaitFor([&] {
			chooser = file->property("builtin").value<QObject *>();
			return chooser != nullptr && chooser->property("opened").toBool();
		}, 3000));
		CHECK(chooser != nullptr && chooser->property("folder").toUrl() == folder && chooser->property("name").toString() == name);
	}
	return file;
}

/* the file dialog cancelled as a person cancels it: Chimera's chooser closed, or the system's dialog answered Cancel */
void cancel(QObject *file)
{
	if (QObject *chooser = file->property("builtin").value<QObject *>(); chooser != nullptr && !file->property("usesSystem").toBool())
		QMetaObject::invokeMethod(chooser, "close");
	else
	{
		QMetaObject::invokeMethod(file, "close");
		QMetaObject::invokeMethod(file, "finishSystem", Q_ARG(QVariant, false));
	}
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	if (argc < 2)
	{
		std::fprintf(stderr, "usage: test-core-log <work folder>\n");
		return 2;
	}
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	const fs::path work = fs::absolute(argv[1]);
	std::error_code ec;
	fs::remove_all(work, ec);
	fs::create_directories(work);

	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	vm::PathsViewModel paths(d);
	/* Paths' folders are under the program's folder: here, the work folder */
	paths.programFolder.set(work.string());
	qt::QmlViewModel sessionQml(session), pathsQml(paths);
	vm::Picture picture;
	qt::PictureFiles pictureFiles(picture);

	QQmlApplicationEngine engine;
	qt::PortalFileChooser portalChooser;
	qt::FilePlaces filePlaces;
	engine.rootContext()->setContextProperty(QStringLiteral("portalChooser"), &portalChooser);
	engine.rootContext()->setContextProperty(QStringLiteral("filePlaces"), &filePlaces);
	engine.rootContext()->setContextProperty(QStringLiteral("localFiles"), &pictureFiles);
	engine.rootContext()->setContextProperty(QStringLiteral("sessionVm"), &sessionQml);
	engine.rootContext()->setContextProperty(QStringLiteral("pathsVm"), &pathsQml);
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(window));

	/* no core open: the Output folder itself, made, and the name Chimera's log is given */
	const fs::path output = work / "output";
	QUrl folder;
	QString name;
	QObject *file = askedWhere(window, folder, name);
	CHECK(file != nullptr);
	if (file == nullptr) return 1;
	std::printf("the file dialog: %s\n", file->property("usesSystem").toBool() ? "the system's" : "Chimera's own chooser");
	std::printf("no core open: offered in %s as \"%s\"\n", qPrintable(folder.toLocalFile()), qPrintable(name));
	CHECK(path(folder.toLocalFile().toStdString()) == path(output));
	CHECK(fs::is_directory(output));
	CHECK(name.startsWith(QStringLiteral("Chimera core log ")) && name.endsWith(QStringLiteral(".txt")));
	/* cancelled: nothing is kept, and the Output folder made for the dialog goes again, as
	 * Output is made on first use (owner, 2026-11-26; user-decided, 2026-12-15) */
	cancel(file);
	CHECK(QTest::qWaitFor([&] { return !file->property("shown").toBool(); }, 3000));
	CHECK(session.coreLogPath.get().empty());
	QCoreApplication::processEvents();
	std::printf("cancelled: the Output folder %s\n", fs::exists(output) ? "is left behind" : "is gone again");
	CHECK(!fs::exists(output));

	/* a core open (its id "synth"): its own folder of Output, made as the dialog opens */
	const fs::path own = output / "synth";
	CHECK(!fs::exists(own));
	session.coreName.set("Synth");
	session.coreId.set("synth");
	session.isOpen.set(true);
	CHECK(QTest::qWaitFor([&] { return sessionQml.value(QStringLiteral("isOpen")).toBool(); }, 3000));
	file = askedWhere(window, folder, name);
	CHECK(file != nullptr);
	if (file == nullptr) return 1;
	std::printf("the synthetic core open: offered in %s as \"%s\"\n", qPrintable(folder.toLocalFile()), qPrintable(name));
	CHECK(path(folder.toLocalFile().toStdString()) == path(own));
	CHECK(fs::is_directory(own));
	CHECK(name.startsWith(QStringLiteral("Synth core log ")) && name.endsWith(QStringLiteral(".txt")));

	/* Save as it is offered: the log is kept in that file, in the core's folder. Chimera's chooser is
	 * pressed; the system's dialog is answered as it answers, with the file it was given */
	if (QObject *chooser = file->property("builtin").value<QObject *>(); chooser != nullptr && !file->property("usesSystem").toBool())
		QMetaObject::invokeMethod(chooser, "acceptPressed");
	else
	{
		QMetaObject::invokeMethod(file, "close");
		QMetaObject::invokeMethod(file, "finishSystem", Q_ARG(QVariant, true));
	}
	CHECK(QTest::qWaitFor([&] { return !session.coreLogPath.get().empty(); }, 3000));
	const fs::path kept = session.coreLogPath.get();
	std::printf("the log is kept in %s\n", kept.string().c_str());
	CHECK(path(kept.parent_path()) == path(own) && kept.filename().string() == name.toStdString());
	CHECK(fs::is_regular_file(kept));
	std::string error;
	session.run("stopCoreLog", {}, error);

	/* the core's folder there before the dialog, empty: cancelled, it stays */
	fs::remove(kept, ec);
	CHECK(fs::is_directory(own) && fs::is_empty(own, ec));
	file = askedWhere(window, folder, name);
	CHECK(file != nullptr);
	if (file == nullptr) return 1;
	cancel(file);
	CHECK(QTest::qWaitFor([&] { return !file->property("shown").toBool(); }, 3000));
	QCoreApplication::processEvents();
	std::printf("the core's folder there before, cancelled: %s\n", fs::is_directory(own) ? "kept" : "removed");
	CHECK(fs::is_directory(own));
	session.isOpen.set(false);
	QCoreApplication::processEvents();

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
