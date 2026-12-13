/* Encode Video's One file at the largest size (issue 815), in the window:
 * the box ticked with the mouse sets the option, and Pad, greyed without a
 * size, is offered with it; with a size set (Resize to) the box is greyed
 * and the window says the video is one file at that size already. The
 * window over a stand-in for its view models, drawn as the program draws it.
 *   test-encode-window */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>

#include <cstdio>

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

const char *const kWindow = R"QML(
import QtQuick
import "qrc:/chimera"
EncodeVideo {
    visible: true
    vm: QtObject {
        property string output: "/videos/run.mp4"
        property string command: "-c:v libx264 -f mp4"
        property string preset: "encoder.preset_mp4"
        property int fromFrame: 0
        property int toFrame: 99
        property bool resize: false
        property int width: 640
        property int height: 480
        property bool pad: false
        property bool oneFile: false
        property bool changeFrameRate: false
        property int frameRate: 60
        property bool audioSync: true
        property bool captureOsd: false
        property bool captureLua: false
        property string phase: "idle"
        property string status: ""
        property int framesDone: 0
        property int frameCount: 0
        property real levelLeft: 0
        property real levelRight: 0
        property string written: ""
        property string error: ""
        function run(name, args) { return "" }
        function rows(name) { return [] }
    }
    session: QtObject { property string projectPath: ""; property string gameName: "" }
    pianoRoll: QtObject { function rows(name) { return [] } }
    paths: QtObject { function run(name, args) { return "." } }
    files: QtObject {
        function exists(path) { return false }
        function folderUrl(path) { return "" }
        function localPath(url) { return "" }
    }
}
)QML";

QQuickItem *named(QQuickWindow *window, const char *name)
{
	return window->findChild<QQuickItem *>(QString::fromLatin1(name));
}

void click(QQuickWindow *window, QQuickItem *item)
{
	const QPointF at = item->mapToScene(QPointF(item->height() / 2, item->height() / 2));
	QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, at.toPoint());
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQmlApplicationEngine engine;
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(window));
	window->requestActivate();
	QObject *vm = window->property("vm").value<QObject *>();
	QQuickItem *box = named(window, "oneFileBox"), *note = named(window, "oneFileNote"), *pad = named(window, "padBox");
	CHECK(vm != nullptr && box != nullptr && note != nullptr && pad != nullptr);
	if (vm == nullptr || box == nullptr || note == nullptr || pad == nullptr) return 1;

	/* no size set: the box is offered, nothing said beside it, Pad greyed */
	CHECK(box->isEnabled() && note->property("text").toString().isEmpty() && !pad->isEnabled());
	/* ticked: the option is on, and Pad is offered for the pictures smaller than the largest */
	click(window, box);
	CHECK(QTest::qWaitFor([&] { return vm->property("oneFile").toBool(); }, 2000));
	CHECK(pad->isEnabled());
	std::printf("ticked: oneFile %s, Pad %s\n", vm->property("oneFile").toBool() ? "on" : "off", pad->isEnabled() ? "offered" : "greyed");

	/* a size set: the box is greyed and the window says why */
	vm->setProperty("resize", true);
	CHECK(QTest::qWaitFor([&] { return !box->isEnabled(); }, 2000));
	const QString said = note->property("text").toString();
	std::printf("with a size set: the box %s, beside it \"%s\"\n", box->isEnabled() ? "offered" : "greyed", qPrintable(said));
	/* (the key itself: the test loads no language) */
	CHECK(said == QStringLiteral("encode_video.a_size_is_set_one_file") && note->isVisible());
	vm->setProperty("resize", false);
	CHECK(QTest::qWaitFor([&] { return box->isEnabled(); }, 2000));
	CHECK(note->property("text").toString().isEmpty());

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
