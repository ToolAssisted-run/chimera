/* Locate Project Files, the window that lists a project's files and firmware
 * that were not found (ProjectFiles.qml), over a stand-in for the session
 * with the rows of the reporter's project (issue 799): a disc image, a hard
 * disk image and a firmware, its name with its file's. At its size when it
 * opens the window shows the disc's and the firmware's names whole. A
 * column's heading dragged by its right edge makes the column narrower or
 * wider, its cells with it; a name the column cuts short is shown whole in
 * a tooltip under the pointer, and a name shown whole has none. Columns
 * dragged wider than the list scroll sideways, as the other lists do
 * (issue 796), and nothing of the rows is seen under either scroll bar
 * (issue 826). The pointer is a real one, through Qt's test module.
 *   test-project-files-window */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStyleHints>
#include <QTest>

#include <cmath>
#include <cstdio>

#include "rows_and_bar.hpp"

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

/* the window over a stand-in for the session: its waiting project's rows,
 * as the session gives them (name, slot, status and its words, hashes) */
const char *const kWindow = R"QML(
import QtQuick
import QtQuick.Controls
import "qrc:/chimera"
ProjectFiles {
    // the tooltip every item shares
    readonly property QtObject tip: tipSource.ToolTip.toolTip
    Item { id: tipSource }
    session: QtObject {
        property bool resolvingFiles: true
        property string error: ""
        property ListModel files: ListModel {
            ListElement { name: "en_windows_xp_professional_with_service_pack_3_x86_cd_x14-92413.iso"; slot: "cdrom"; status: 0; statusText: "found, hash matches"; sha1: "1c735b38931bf57fb14ebd9a9ba253ceb443d459"; actualSha1: "" }
            ListElement { name: "hdd-raw-4GB.img"; slot: "hdd"; status: 0; statusText: "found, hash matches"; sha1: "0b5e6e1a7e2ab0c2d1c3a5a24b7b4e3b8d0a9f11"; actualSha1: "" }
            ListElement { name: "[SCSI] Rancho RT1000B (rtbios_version_8.10R.bin)"; slot: "firmware"; status: 1; statusText: "not found"; sha1: "8e1e5ab6ff4b2ac9b5b1e2e4d0b5a6c7d8e9f001"; actualSha1: "" }
        }
        function rows(name) { return files }
        function run(command, args) { return 0 }
    }
    visible: true
}
)QML";

QQuickItem *findNamed(QQuickItem *item, const QString &name)
{
	if (item->objectName() == name) return item;
	for (QQuickItem *child : item->childItems())
		if (QQuickItem *found = findNamed(child, name)) return found;
	return nullptr;
}

/* a heading's right edge dragged this far, as a person drags it */
void dragEdge(QQuickWindow *window, QQuickItem *heading, int dx)
{
	QQuickItem *edge = findNamed(heading, QStringLiteral("columnEdge"));
	CHECK(edge != nullptr);
	if (edge == nullptr) return;
	/* not taken for the second click of a double click */
	QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 50);
	const QPoint grab = edge->mapToScene(QPointF(edge->width() / 2, edge->height() / 2)).toPoint();
	QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, grab);
	QTest::mouseMove(window, grab + QPoint(dx / 2, 0));
	QTest::mouseMove(window, grab + QPoint(dx, 0));
	QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, grab + QPoint(dx, 0));
}

/* warnings from the window's QML (a binding loop, a property not found), each said and counted */
int qmlWarnings = 0;
void countWarnings(QtMsgType type, const QMessageLogContext &, const QString &message)
{
	std::fprintf(stderr, "%s\n", qPrintable(message));
	if (type != QtDebugMsg && type != QtInfoMsg && message.contains(QLatin1String("qrc:/"))) qmlWarnings++;
}

QPoint middle(QQuickItem *item)
{
	return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
}

} // namespace

int main(int argc, char **argv)
{
	qInstallMessageHandler(countWarnings);
	QGuiApplication app(argc, argv);
	/* the program's own style, whose scroll bars are measured here (issue 826) */
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	QQmlApplicationEngine engine;
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(window));
	auto *list = window->findChild<QQuickItem *>(QStringLiteral("projectFileList"));
	auto *headings = window->findChild<QQuickItem *>(QStringLiteral("projectFileHeadings"));
	QQuickItem *heading[3] = {};
	for (int i = 0; i < 3; i++) heading[i] = findNamed(window->contentItem(), QStringLiteral("projectFileHeading%1").arg(i));
	CHECK(list != nullptr && headings != nullptr && heading[0] != nullptr && heading[1] != nullptr && heading[2] != nullptr);
	if (list == nullptr || headings == nullptr || heading[0] == nullptr || heading[1] == nullptr || heading[2] == nullptr) return 1;
	CHECK(QTest::qWaitFor([&] { return list->property("count").toInt() == 3 && rows_and_bar::rowAt(list, 2) != nullptr; }, 3000));
	QQuickItem *firmware = rows_and_bar::rowAt(list, 2), *disc = rows_and_bar::rowAt(list, 0);
	CHECK(firmware != nullptr && disc != nullptr);
	if (firmware == nullptr || disc == nullptr) return 1;
	QQuickItem *firmwareName = findNamed(firmware, QStringLiteral("projectFileCell0"));
	QQuickItem *firmwareSlot = findNamed(firmware, QStringLiteral("projectFileCell1"));
	QQuickItem *discName = findNamed(disc, QStringLiteral("projectFileCell0"));
	CHECK(firmwareName != nullptr && firmwareSlot != nullptr && discName != nullptr);
	if (firmwareName == nullptr || firmwareSlot == nullptr || discName == nullptr) return 1;
	QObject *tip = window->property("tip").value<QObject *>();
	CHECK(tip != nullptr);
	if (tip == nullptr) return 1;
	/* what the shared tooltip says while it shows, empty while it does not */
	auto shownTip = [&]() -> QString { return tip->property("visible").toBool() ? tip->property("text").toString() : QString(); };

	/* at its size when it opens: the firmware's name whole, no scroll bar along the bottom */
	const QString firmwareText = firmwareName->property("text").toString();
	std::printf("window %d wide; the File column %.0f wide; the firmware's name needs %.0f, the disc's %.0f\n", window->width(),
	            heading[0]->width(), firmwareName->implicitWidth(), discName->implicitWidth());
	CHECK(!firmwareName->property("truncated").toBool());
	CHECK(!discName->property("truncated").toBool());
	QQuickItem *across = rows_and_bar::acrossOf(list);
	CHECK(across != nullptr && !across->isVisible());

	/* the pointer on the firmware's name, shown whole: no tooltip */
	QTest::mouseMove(window, middle(firmwareName));
	QTest::qWait(1500);
	std::printf("the pointer on the whole name: tooltip [%s]\n", qPrintable(shownTip()));
	CHECK(shownTip().isEmpty());

	/* the File column dragged narrower than the name: the cells follow the heading, the name is cut
	 * short, and shown whole in a tooltip under the pointer */
	const qreal was = heading[0]->width();
	dragEdge(window, heading[0], -200);
	CHECK(QTest::qWaitFor([&] { return std::abs(firmwareName->width() - heading[0]->width()) < 0.5; }, 2000));
	std::printf("the File column dragged: %.0f wide, then %.0f; the name's cell %.0f, cut short %d\n", was, heading[0]->width(),
	            firmwareName->width(), firmwareName->property("truncated").toBool());
	CHECK(heading[0]->width() < was - 150);
	CHECK(firmwareName->property("truncated").toBool());
	/* the next column's heading and cells placed again (at the window's next frame) */
	CHECK(QTest::qWaitFor([&] { return std::abs(heading[1]->x() - heading[0]->width()) < 0.5 && std::abs(firmwareSlot->x() - heading[1]->x()) < 0.5; }, 2000));
	QTest::mouseMove(window, middle(firmwareName) + QPoint(3, 0));
	CHECK(QTest::qWaitFor([&] { return shownTip() == firmwareText; }, 3000));
	std::printf("the pointer on the name cut short: tooltip [%s]\n", qPrintable(shownTip()));
	/* the slot beside it, shown whole: the tooltip goes, and none shows */
	QTest::mouseMove(window, middle(firmwareSlot));
	CHECK(QTest::qWaitFor([&] { return shownTip().isEmpty(); }, 3000));
	QTest::qWait(1500);
	CHECK(shownTip().isEmpty());

	/* the File column dragged wider than the list: the rows and headings scroll sideways, with a bar
	 * along the bottom, the last column out from under the bar down the side (issue 796) */
	dragEdge(window, heading[0], 400);
	CHECK(QTest::qWaitFor([&] { return std::abs(firmwareName->width() - heading[0]->width()) < 0.5; }, 2000));
	const qreal columns = window->property("columnsWidth").toDouble();
	std::printf("the File column dragged wider: %.0f wide, the columns %.0f, in a list %.0f wide\n", heading[0]->width(), columns, list->width());
	CHECK(heading[0]->width() > 550);
	CHECK(columns > list->width());
	CHECK(QTest::qWaitFor([&] { return across->isVisible(); }, 2000));
	CHECK(rows_and_bar::sideways(list, headings, "Locate Project Files") == 0);
	CHECK(rows_and_bar::rowsUnderBar(list, "Locate Project Files") == 0);
	/* and wherever it is scrolled, nothing of the rows is seen under either bar (issue 826) */
	CHECK(rows_and_bar::seenUnderBars(list, "Locate Project Files") == 0);

	std::printf("QML warnings: %d\n", qmlWarnings);
	CHECK(qmlWarnings == 0);
	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
