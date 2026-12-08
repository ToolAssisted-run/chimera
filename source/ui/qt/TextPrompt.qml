// A dialog asking for a line of text, as wide as its field, with Enter as
// OK (issues 437, 455): TAStudio's branch and marker texts. The field has
// the keyboard when it opens, its text all selected, from a button or a
// menu alike (FieldDialog, issue 747). Layout and bindings only.
import QtQuick
import QtQuick.Controls

FieldDialog {
    id: prompt
    property alias text: line.text
    property alias placeholderText: line.placeholderText
    field: line
    TextField {
        id: line
        objectName: "promptField"
        implicitWidth: 300
        onAccepted: prompt.accept()
    }
}
