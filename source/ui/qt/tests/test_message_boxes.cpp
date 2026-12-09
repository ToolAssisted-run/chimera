/* The window's message dialogs (MessageBox.qml, issue 764): each one opened
 * over a main window 1600 pixels wide, in English, and measured. Help > Export
 * Core Log...'s four questions (CoreLog.qml, the first as the menu entry asks
 * it), the long seek's question (LongSeek.qml) and a short message: each is
 * well under the window's width, at most a message's width and its margins,
 * its long text wrapped onto lines that fill it, and in the middle of the
 * window. Before, the Export Core Log question was as wide as the window,
 * its text a 420 pixel column at its left. And over a window 420 pixels
 * wide, the question is no wider than the window. "message boxes" checks
 * that every other message dialog is a MessageBox too.
 *   test-message-boxes */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <cmath>
#include <cstdio>

#include "../translations.hpp"

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

const char *const kWindow = R"QML(
import QtQuick
import QtQuick.Controls
import "qrc:/chimera"
ApplicationWindow {
    width: 1600; height: 900; visible: true
    property alias stand: stand
    // a stand-in for the session: what the core log's and the long seek's dialogs read
    QtObject {
        id: stand
        property string coreLogPath: ""
        property bool isOpen: false
        property string coreId: ""
        property string longSeekQuestion: ""
        property double longSeekTo: -1
        property double longSeekProgress: 0
        property string longSeekRemainingText: ""
        property string longSeekSpeedText: ""
        property string longSeekTimeText: ""
        function run(name, args) { return name === "coreLogSize" ? 2048000 : "" }
    }
    QtObject { id: paths; function run(name, args) { return "" } }
    CoreLog { objectName: "coreLog"; session: stand; paths: paths }
    LongSeek { anchors.fill: parent; session: stand }
    MessageBox { objectName: "shortBox"; title: "Saved"; text: "Saved."; standardButtons: Dialog.Ok }
}
)QML";

/* Qt's warnings of a binding loop, counted. A dialog whose text a C++ object
 * changes (the session's) gets one from Qt's Dialog, before this change as
 * after it: main's LongSeek.qml gave the long seek test the same two. The
 * dialogs whose text does not change must open without one */
int bindingLoops = 0;
QtMessageHandler qtHandler = nullptr;
void countLoops(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
	if (message.contains(QLatin1String("Binding loop"))) bindingLoops++;
	qtHandler(type, context, message);
}

/* the item a dialog is drawn in */
QQuickItem *drawnIn(QObject *dialog)
{
	auto *content = dialog->property("contentItem").value<QQuickItem *>();
	for (QQuickItem *item = content; item != nullptr; item = item->parentItem())
		if (QString(item->metaObject()->className()).contains(QLatin1String("PopupItem"))) return item;
	return nullptr;
}

/* the widest a message's text runs before it wraps, and the most a dialog adds
 * to it: its padding and frame */
constexpr double kTextWidth = 480, kMargins = 60;

/* a dialog opened over the window: as wide as its text and its margins, at
 * most, well under the window's width; its text, when long, wrapped onto lines
 * that fill it; in the middle of the window */
void measure(QQuickWindow *window, QObject *dialog, const char *what, bool longText)
{
	CHECK(dialog != nullptr);
	if (dialog == nullptr) return;
	if (!dialog->property("opened").toBool()) QMetaObject::invokeMethod(dialog, "open");
	CHECK(QTest::qWaitFor([&] { return dialog->property("opened").toBool(); }, 3000));
	QQuickItem *drawn = drawnIn(dialog);
	auto *text = window->findChild<QQuickItem *>(dialog->objectName() + QStringLiteral("Text"));
	CHECK(drawn != nullptr && text != nullptr);
	if (drawn == nullptr || text == nullptr) return;
	const QRectF box = drawn->mapRectToScene(QRectF(0, 0, drawn->width(), drawn->height()));
	const QRectF words = text->mapRectToScene(QRectF(0, 0, text->width(), text->height()));
	const int lines = text->property("lineCount").toInt();
	const double used = text->property("contentWidth").toDouble();
	std::printf("%s: %.0fx%.0f at (%.0f, %.0f) over a %dx%d window; its text %.0f wide (%.0f used), %d lines, %.0f on one line\n", what,
				box.width(), box.height(), box.x(), box.y(), window->width(), window->height(), words.width(), used, lines,
				text->implicitWidth());
	/* narrow: its text's width and margins at most, well under the window's */
	CHECK(words.width() <= kTextWidth + 0.5);
	CHECK(box.width() <= words.width() + kMargins || box.width() <= 320);
	CHECK(box.width() < window->width() / 2.0);
	/* its text inside it */
	CHECK(box.contains(words));
	if (longText)
	{
		/* a long text wrapped, at the most a message runs, onto lines that fill it */
		CHECK(text->implicitWidth() > kTextWidth);
		CHECK(lines > 1);
		CHECK(words.width() >= kTextWidth - 0.5);
		CHECK(used >= words.width() * 0.8);
	}
	else
		CHECK(lines == 1);
	/* in the middle of the window */
	CHECK(std::abs(box.center().x() - window->width() / 2.0) <= 2);
	CHECK(std::abs(box.center().y() - window->height() / 2.0) <= 2);
	QMetaObject::invokeMethod(dialog, "close");
	CHECK(QTest::qWaitFor([&] { return !dialog->property("visible").toBool(); }, 3000));
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	qtHandler = qInstallMessageHandler(countLoops);
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	/* the window's words, in English: the messages as long as people read them */
	CHECK(chimera::qt::useLanguage(app, QStringLiteral("en")));
	QQmlApplicationEngine engine;
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(window));
	CHECK(window->width() >= 1600);
	QObject *stand = window->property("stand").value<QObject *>();
	QObject *log = window->findChild<QObject *>(QStringLiteral("coreLog"));
	CHECK(stand != nullptr && log != nullptr);
	if (stand == nullptr || log == nullptr) return 1;
	auto dialog = [&](const char *name) { return window->findChild<QObject *>(QString::fromLatin1(name)); };

	/* Help > Export Core Log...: what the log is, as the menu entry asks it */
	QObject *about = dialog("coreLogAboutDialog");
	CHECK(about != nullptr);
	QMetaObject::invokeMethod(log, "ask");
	CHECK(QTest::qWaitFor([&] { return about != nullptr && about->property("opened").toBool(); }, 3000));
	measure(window, about, "what the core log is", true);
	/* then the restart offered, or, with no core open, what to do next */
	measure(window, dialog("coreLogRebootDialog"), "the restart offered", true);
	measure(window, dialog("coreLogInfoDialog"), "what to do next", true);
	std::printf("binding loops Qt warned of, the texts fixed: %d\n", bindingLoops);
	CHECK(bindingLoops == 0);
	/* while the log is kept, whether to stop it: its file's path among its words */
	stand->setProperty("coreLogPath", QStringLiteral("C:/Users/someone/Documents/Chimera/output/xemu/xemu core log 2026-12-08 21.05.38.txt"));
	measure(window, dialog("coreLogOffDialog"), "whether to stop the log", true);
	stand->setProperty("coreLogPath", QString());
	/* a long seek's question, as the session asks it */
	stand->setProperty("longSeekQuestion",
					   QStringLiteral("Going to frame 900,000 replays 899,000 frames from the nearest saved state, which takes a while. "
									  "Go there anyway? No goes to the nearest saved state instead."));
	CHECK(QTest::qWaitFor([&] { return dialog("longSeekQuestion") != nullptr && dialog("longSeekQuestion")->property("opened").toBool(); }, 3000));
	measure(window, dialog("longSeekQuestion"), "the long seek's question", true);
	/* a short message: no wider than its title and buttons need */
	measure(window, dialog("shortBox"), "a short message", false);

	/* over a narrow window, no wider than the window */
	if (about == nullptr) return 1;
	window->resize(420, 600);
	auto *content = qobject_cast<QQuickItem *>(log);
	CHECK(content != nullptr && QTest::qWaitFor([&] { return content->width() == 420; }, 3000));
	QMetaObject::invokeMethod(about, "open");
	CHECK(QTest::qWaitFor([&] { return about->property("opened").toBool(); }, 3000));
	if (QQuickItem *drawn = drawnIn(about); drawn != nullptr)
	{
		const QRectF box = drawn->mapRectToScene(QRectF(0, 0, drawn->width(), drawn->height()));
		std::printf("what the core log is, over a 420 wide window: %.0f wide at x %.0f\n", box.width(), box.x());
		CHECK(box.width() <= 420 - 40 && box.x() >= 20);
	}
	else
		CHECK(false);

	std::printf("binding loops Qt warned of, all told: %d\n", bindingLoops);
	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
