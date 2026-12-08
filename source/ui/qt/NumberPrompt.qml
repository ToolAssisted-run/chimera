// A dialog asking for a whole number, with the number's box ready to type
// in when it opens, its number all selected: from a hotkey such as Ctrl+G
// (issue 621: the window did not give it the keyboard, and the box had to be
// clicked first) or a menu's row (FieldDialog, issue 747). Enter is OK.
// TAStudio's Insert # Frames, Clone # Times and Auto-hold's value. Layout
// and bindings only.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

FieldDialog {
    id: prompt
    property string question: ""
    property alias from: box.from
    property alias to: box.to
    property alias value: box.value
    field: box
    // opens with the number to start from
    function openWith(start) { prompt.value = start; prompt.open() }
    ColumnLayout {
        Label { text: prompt.question; visible: text !== "" }
        SpinBox {
            id: box
            objectName: "numberBox"
            editable: true
            // Enter in the box is OK
            Keys.onReturnPressed: { box.focus = false; prompt.accept() }
            Keys.onEnterPressed: { box.focus = false; prompt.accept() }
        }
    }
}
