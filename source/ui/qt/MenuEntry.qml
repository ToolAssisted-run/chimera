import QtQuick
import QtQuick.Controls

// A menu's row with Chimera's image margin: a row without an icon or a tick
// keeps its text in line with the rows that have one.
MenuItem {
    // 16, the style's icon size, and not icon.width: a submenu's row takes its
    // icon from the submenu, whose width is 0 when it has no icon
    leftPadding: padding + (icon.source.toString() === "" && !checkable ? 16 + spacing : 0)
}
