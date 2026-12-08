/* A dialog with a field, opened from a right-click menu, has its field ready
 * to type in, as when it is opened by a button (issue 747): the field has the
 * keyboard with its whole text selected, what is typed replaces that text,
 * and Enter is OK. Before, the menu, closing just after its row had opened
 * the dialog, gave the keyboard back to the window it opened from, and the
 * field had to be clicked first. The window here is TAStudio's shape: the
 * piano roll has the keyboard, and its menu, the Branches list's and the
 * Markers list's open the same dialogs (TextPrompt, NumberPrompt and
 * FieldDialog) the same way as TAStudio.qml's (tastudio-menu-prompts.py
 * checks that TAStudio.qml's rows open them). Each menu is opened by a real
 * right-click and its row picked by a real click, in Chimera's style, where a
 * menu is a window of its own; the keys are real ones too. It runs on an X
 * server (x-server-run.py): Qt's offscreen platform does not move the
 * keyboard as a desktop does, and there the field kept it even before. */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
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
import QtQuick.Controls
import "qrc:/chimera"
ApplicationWindow {
    width: 800; height: 500; visible: true
    // what each dialog's OK did
    property string outcome: ""
    property alias rollMenu: rollMenu
    property alias branchMenu: branchMenu
    property alias markerMenu: markerMenu
    property alias insertDialog: insertDialog
    property alias cloneDialog: cloneDialog
    property alias markerDialog: markerDialog
    property alias branchTextDialog: branchTextDialog
    property alias markerFrameDialog: markerFrameDialog
    // the piano roll, which has the keyboard, then the Branches and Markers lists
    Item {
        id: roll
        objectName: "roll"
        focus: true
        x: 0; y: 0; width: 400; height: 500
        TapHandler { acceptedButtons: Qt.RightButton; onTapped: rollMenu.popup() }
    }
    Item {
        x: 400; y: 0; width: 400; height: 250
        TapHandler { acceptedButtons: Qt.RightButton; onTapped: branchMenu.popup() }
    }
    Item {
        x: 400; y: 250; width: 400; height: 250
        TapHandler { acceptedButtons: Qt.RightButton; onTapped: markerMenu.popup() }
    }
    Menu {
        id: rollMenu
        delegate: MenuEntry {}
        Action { text: "Set Markers" }
        Action { text: "Set Marker with Text"; onTriggered: markerDialog.openFor(12, "") }
        Action { text: "Insert"; onTriggered: outcome = "insert 1" }
        Action { text: "Insert # of Frames"; onTriggered: insertDialog.open() }
        Action { text: "Clone" }
        Action { text: "Clone # Times"; onTriggered: cloneDialog.open() }
    }
    Menu {
        id: branchMenu
        delegate: MenuEntry {}
        Action { text: "Add" }
        Action { text: "Add with Text"; onTriggered: branchTextDialog.openFor("add") }
        Action { text: "Update" }
        Action { text: "Update with Text"; onTriggered: branchTextDialog.openFor("update") }
        Action { text: "Edit Text"; onTriggered: branchTextDialog.openFor("rename") }
    }
    Menu {
        id: markerMenu
        delegate: MenuEntry {}
        Action { text: "Jump To" }
        Action { text: "Edit Text"; onTriggered: markerDialog.openFor(30, "boss door") }
        Action { text: "Edit Frame (Alt + Drag)"; onTriggered: markerFrameDialog.openFor(30) }
    }
    NumberPrompt {
        id: insertDialog
        title: "Insert Frames"
        question: "How many?"
        anchors.centerIn: parent
        from: 1; to: 1000000; value: 1
        onAccepted: outcome = "insert " + insertDialog.value
    }
    NumberPrompt {
        id: cloneDialog
        title: "Clone the frames picked how many times?"
        anchors.centerIn: parent
        from: 1; to: 100000; value: 1
        onAccepted: outcome = "clone " + cloneDialog.value
    }
    TextPrompt {
        id: branchTextDialog
        property string doing: "add"
        function openFor(what) {
            branchTextDialog.doing = what
            branchTextDialog.text = what === "add" ? "" : "Branch 2"
            branchTextDialog.open()
        }
        title: "Branch text"
        anchors.centerIn: parent
        placeholderText: "Branch 3 if empty"
        onAccepted: outcome = doing + " " + branchTextDialog.text
    }
    TextPrompt {
        id: markerDialog
        property int frame: 0
        function openFor(f, text) { markerDialog.frame = f; markerDialog.text = text; markerDialog.open() }
        title: "Marker on frame " + markerDialog.frame
        anchors.centerIn: parent
        onAccepted: outcome = "marker " + markerDialog.frame + " " + markerDialog.text
    }
    // TAStudio's Edit Marker Frame, a FieldDialog of its own
    FieldDialog {
        id: markerFrameDialog
        property int frame: 0
        function openFor(f) { markerFrameDialog.frame = f; markerFrameText.text = String(f); markerFrameDialog.open() }
        title: "Marker for frame " + markerFrameDialog.frame
        anchors.centerIn: parent
        field: markerFrameText
        TextField {
            id: markerFrameText
            validator: IntValidator { bottom: 0 }
            onAccepted: markerFrameDialog.accept()
        }
        onAccepted: outcome = "move " + markerFrameDialog.frame + " " + markerFrameText.text
    }
}
)QML";

QPoint middle(QQuickItem *item)
{
	return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
}

/* the row of the menu with this text, clicked, as a person picks it */
bool pick(QObject *menu, const QString &text)
{
	const int count = menu->property("count").toInt();
	for (int i = 0; i < count; i++)
	{
		QQuickItem *row = nullptr;
		QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, i));
		if (row == nullptr || row->property("text").toString() != text) continue;
		QQuickWindow *where = row->window();
		if (where == nullptr) return false;
		QTest::mouseMove(where, middle(row));
		QTest::mouseClick(where, Qt::LeftButton, Qt::NoModifier, middle(row));
		return true;
	}
	return false;
}

struct Case
{
	const char *menu;    /* the window's property holding the menu */
	QPoint at;           /* where it is right-clicked */
	const char *row;     /* the row picked */
	const char *dialog;  /* the window's property holding the dialog it opens */
	const char *shown;   /* the field's text when the dialog opens */
	const char *typed;   /* what is typed over it */
	const char *done;    /* what OK did */
};

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	QQmlApplicationEngine engine;
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	window->requestActivate();
	CHECK(QTest::qWaitForWindowActive(window));
	auto *roll = window->findChild<QQuickItem *>(QStringLiteral("roll"));
	CHECK(roll != nullptr && roll->hasActiveFocus());
	if (roll == nullptr) return 1;

	const Case cases[] = {
		{"rollMenu", {200, 250}, "Insert # of Frames", "insertDialog", "1", "42", "insert 42"},
		{"rollMenu", {200, 250}, "Clone # Times", "cloneDialog", "1", "7", "clone 7"},
		{"rollMenu", {200, 250}, "Set Marker with Text", "markerDialog", "", "start", "marker 12 start"},
		{"branchMenu", {600, 120}, "Add with Text", "branchTextDialog", "", "left", "add left"},
		{"branchMenu", {600, 120}, "Update with Text", "branchTextDialog", "Branch 2", "right", "update right"},
		{"markerMenu", {600, 380}, "Edit Text", "markerDialog", "boss door", "door", "marker 30 door"},
		{"markerMenu", {600, 380}, "Edit Frame (Alt + Drag)", "markerFrameDialog", "30", "45", "move 30 45"},
	};
	for (const Case &c : cases)
	{
		std::printf("%s\n", c.row);
		window->setProperty("outcome", QString());
		QObject *menu = window->property(c.menu).value<QObject *>();
		QObject *dialog = window->property(c.dialog).value<QObject *>();
		CHECK(menu != nullptr && dialog != nullptr);
		if (menu == nullptr || dialog == nullptr) return 1;

		QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, c.at);
		CHECK(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 2000));
		CHECK(pick(menu, QString::fromLatin1(c.row)));
		CHECK(QTest::qWaitFor([&] { return dialog->property("opened").toBool() && !menu->property("visible").toBool(); }, 2000));
		/* everything the menu's closing does is done by now */
		QTest::qWait(200);
		QGuiApplication::processEvents();

		/* the dialog's field has the keyboard, in the window that has it,
		 * with all its text selected */
		auto *box = qobject_cast<QQuickItem *>(dialog->property("contentItem").value<QObject *>());
		QQuickItem *focused = window->activeFocusItem();
		std::printf("  keyboard on %s, window %s\n", focused != nullptr ? qPrintable(focused->objectName() + " " + focused->metaObject()->className()) : "nothing",
		            QGuiApplication::focusWindow() == window ? "active" : "not active");
		CHECK(QGuiApplication::focusWindow() == window);
		CHECK(box != nullptr && focused != nullptr && box->isAncestorOf(focused));
		CHECK(focused != nullptr && focused->property("text").toString() == QLatin1String(c.shown));
		CHECK(focused != nullptr && focused->property("selectedText").toString() == QLatin1String(c.shown));

		/* typed over, then Enter: the dialog's OK, and it closes */
		for (const char *k = c.typed; *k != 0; k++) QTest::keyClick(window, *k);
		QTest::keyClick(window, Qt::Key_Return);
		CHECK(QTest::qWaitFor([&] { return window->property("outcome").toString() == QLatin1String(c.done); }, 2000));
		std::printf("  done: %s\n", qPrintable(window->property("outcome").toString()));
		CHECK(QTest::qWaitFor([&] { return !dialog->property("visible").toBool(); }, 2000));
		/* a dialog the keys did not close is closed, so the next row starts as the first did */
		if (dialog->property("visible").toBool()) QMetaObject::invokeMethod(dialog, "reject");
		if (menu->property("visible").toBool()) QMetaObject::invokeMethod(menu, "close");
		static_cast<void>(QTest::qWaitFor([&] { return !dialog->property("visible").toBool(); }, 2000));
		/* the keyboard goes back to the roll */
		CHECK(QTest::qWaitFor([&] { return roll->hasActiveFocus(); }, 2000));
	}

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
