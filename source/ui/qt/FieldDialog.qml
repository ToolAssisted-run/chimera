// A dialog with a field to type in, ready for typing when it opens wherever
// it was opened from: a button, a hotkey or a menu's row (issues 621, 747).
// Its field has the keyboard with its whole text selected, so what is typed
// replaces it and Enter is OK. TAStudio's and the main window's dialogs that
// ask for a number or a line of text are made from it (TextPrompt,
// NumberPrompt, Go to Frame, a marker's frame, Autofire).
//
// The keyboard is given to the field once everything the click that opened
// the dialog does is done. A menu's row opens the dialog before the menu
// closes, and Qt, closing the menu, gives the keyboard back to the window it
// opened from (the piano roll, say); given at once, the field lost it
// straight away and had to be clicked first. Layout and bindings only, and
// this one step.
import QtQuick
import QtQuick.Controls

Dialog {
    id: dialog
    // the field that takes the keyboard: a text field or a number box
    property Item field: null
    modal: true
    // a popup's content has the keyboard only when the popup asks for it
    focus: true
    standardButtons: Dialog.Ok | Dialog.Cancel
    function takeKeyboard() {
        if (!dialog.opened || dialog.field === null) return
        dialog.field.forceActiveFocus()
        // a number box's text is its contentItem; a text field is its own
        const text = typeof dialog.field.selectAll === "function" ? dialog.field : dialog.field.contentItem
        if (text) text.selectAll()
    }
    onOpened: Qt.callLater(dialog.takeKeyboard)
}
