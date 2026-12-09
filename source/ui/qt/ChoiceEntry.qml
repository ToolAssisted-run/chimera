import QtQuick
import QtQuick.Controls

// A menu's row that is one of a few choices, as ChoiceAction, for rows made
// by an Instantiator or written out as rows: ticked while it is the one
// chosen, and still ticked when clicked again (issue 767).
MenuEntry {
    id: choice
    // what this row chooses, and what is chosen now
    property var value
    property var chosen
    // the row was clicked: value is to be the one chosen
    signal picked(var value)
    checkable: true
    checked: chosen === value
    onTriggered: {
        choice.picked(choice.value)
        // the click turned the tick over; it follows the choice again
        checked = Qt.binding(() => choice.chosen === choice.value)
    }
}
