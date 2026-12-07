import QtQuick
import QtQuick.Controls

// A menu's row showing its action's own shortcut at its right. A menu takes
// it as `delegate: ShortcutMenuEntry {}`. Given as an object like that, it is
// the menu's delegate before the menu's Actions are made into rows; given by
// the id of a Component elsewhere in the window, it came too late, and the
// Actions had their rows from the style's plain MenuItem: no shortcut shown,
// and their text out of line with the rest (issue 741).
KeyedMenuEntry {
    keys: action && typeof action.shortcut === "string" ? action.shortcut
        : action && action.keysShown ? action.keysShown : ""
}
