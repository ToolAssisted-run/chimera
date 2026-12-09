// A dialog that says one thing: a title, a message and its buttons, in the
// middle of the window it opens over (issue 764). It is as wide as its
// message up to textWidth, where the message wraps onto more lines, and never
// wider than its window less a margin; its title and buttons can make it
// wider. Every dialog of Chimera's whose content is one message is made from
// it ("message boxes" checks the QML).
//
// A wrapped Label reports its unwrapped width as its implicit width, and a
// dialog takes the implicit width of its one child. A dialog holding a long
// message in a Label 420 pixels wide was therefore as wide as the message on
// one line, which a window stops at its own width: the Export Core Log
// question was as wide as the main window, its text 420 pixels of it.
// Here the dialog's content is told its width, and the message fills it.
// The message's width on one line is read from a copy that is never shown
// and never wraps, and the message is given the width worked out from it,
// not the dialog's: either way round the dialog's width followed from the
// message's and the message's from the dialog's, and Qt warned of a binding
// loop. Layout and bindings only.
import QtQuick
import QtQuick.Controls

Dialog {
    id: box
    // the message, wrapped at word ends (anywhere in a word longer than a line, a path say)
    property string text
    // the widest the message runs before it wraps
    property real textWidth: 480
    // what the window leaves the message: its width less 24 pixels a side, taken
    // as the dialog opens (bound to the window's width, a window resized while
    // the dialog was closed made Qt warn of a binding loop, as the recovery
    // dialog's did before it was sized this way)
    property real room: box.textWidth
    onAboutToShow: if (box.parent) box.room = box.parent.width - 48 - box.leftPadding - box.rightPadding
    anchors.centerIn: parent
    modal: true
    contentWidth: Math.max(0, Math.min(oneLine.implicitWidth, box.textWidth, box.room))
    // the message on one line, measured, not shown
    readonly property Text oneLine: Text {
        visible: false
        text: box.text
        font: message.font
    }
    Label {
        id: message
        objectName: box.objectName !== "" ? box.objectName + "Text" : ""
        width: box.contentWidth
        wrapMode: Text.Wrap
        text: box.text
    }
}
