import QtQuick
import QtQuick.Controls

// A menu's row that is one of a few choices (a speed, a size, a memory
// domain), ticked while it is the one chosen. Clicked while ticked, it stays
// ticked (issue 767): a plain checkable row was unticked by the click, and
// as the choice did not change, nothing ticked it again, so the menu showed
// no choice at all. ChoiceEntry is the same row made by an Instantiator.
Action {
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
