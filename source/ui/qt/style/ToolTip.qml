// Copyright (C) 2017 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
// Fusion's tooltip, with this change:
// - over a menu's row, or anything else in a window of a popup's own, the
//   tooltip is a window of its own too. A menu is its own window since issue
//   593, and Qt keeps a tooltip drawn inside a window within that window's
//   edges. A menu's window is only as big as its rows, so the tooltip was
//   pushed down over the row it was about, and on a menu of a single row,
//   such as File > Recent Projects with one project, it was also cut off at
//   the top and bottom (issue 756). As a window of its own it shows whole,
//   above the row, as a tooltip does in any other window. That window is
//   opaque, as a menu's is (issue 687, see drawOpaque). Everywhere else the
//   tooltip is drawn inside its window, as before;
// - as a window of its own, raised over every other window each time it
//   shows, as a menu's is (issue 755, see style/Menu.qml);
// - its own window hidden by this file when it closes, and when the item it
//   is about leaves its window, which Qt did not do once the menu holding
//   that item had closed (issue 791, see hideOwnWindow).
import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl
import QtQuick.Controls.Fusion
import QtQuick.Controls.Fusion.impl
import QtQuick.Window

T.ToolTip {
    id: control

    x: parent ? (parent.width - implicitWidth) / 2 : 0
    y: -implicitHeight - 3

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding)

    margins: 6
    padding: 6

    closePolicy: T.Popup.CloseOnEscape | T.Popup.CloseOnPressOutsideParent | T.Popup.CloseOnReleaseOutsideParent

    /* whether the item the tooltip is about is in a popup's own window, a
     * menu's: one tooltip is shared by every item, so this follows the item
     * it is shown for (issue 756) */
    readonly property bool inPopupWindow: {
        const w = control.parent ? control.parent.Window.window : null
        return w !== null && (w.flags & Qt.WindowType_Mask) === Qt.Popup
    }
    popupType: control.inPopupWindow ? T.Popup.Window : T.Popup.Item

    /* Qt makes a tooltip's own window transparent, as it does a menu's; it is
     * made opaque, in the tooltip's colour, before the window is made on the
     * screen, so that on Windows it is drawn the way the main window is and
     * not as a layered window (issue 687; style/Menu.qml says more).
     * Fusion's tooltip covers its whole window, so it looks the same. */
    function drawOpaque(w) {
        if (w && (w.flags & Qt.WindowType_Mask) === Qt.ToolTip)
            w.color = control.palette.toolTipBase
    }

    /* Qt shows its window again where it last stood among the system's
     * windows; a menu raised since would cover it (issue 755) */
    onAboutToShow: if (control.contentItem) control.drawOpaque(control.contentItem.Window.window)
    onOpened: {
        const w = control.contentItem ? control.contentItem.Window.window : null
        if (w && (w.flags & Qt.WindowType_Mask) === Qt.ToolTip) {
            control.ownWindow = w
            w.raise()
        }
    }

    /* The tooltip's own window while it shows as one, hidden here when the
     * tooltip closes and when the item it is about leaves its window (issue
     * 791). Clicking a menu's row closes the menu, and the row then leaves
     * the menu's window before its tooltip closes. Qt takes the tooltip out
     * of its own window then, and forgets which window that window belongs
     * to, and it hides a tooltip's own window as the tooltip closes only
     * while it knows that: the window stayed on the screen, empty, in the
     * tooltip's colour, until the next tooltip over a menu's row showed in
     * it and closed. */
    property QtObject ownWindow: null
    function hideOwnWindow() {
        if (control.ownWindow && control.ownWindow.visible)
            control.ownWindow.visible = false
        control.ownWindow = null
    }
    onClosed: control.hideOwnWindow()
    function leftWindow() {
        if (control.contentItem && control.contentItem.Window.window !== null)
            return
        control.close()
        control.hideOwnWindow()
    }

    contentItem: Text {
        Window.onWindowChanged: {
            control.drawOpaque(Window.window)
            /* taken out of its own window while it shows (issue 791): once Qt
             * is done, closed if it has not closed by then */
            if (Window.window === null && control.ownWindow !== null)
                Qt.callLater(control.leftWindow)
        }
        text: control.text
        font: control.font
        wrapMode: Text.Wrap
        color: control.palette.toolTipText
    }

    background: Rectangle {
        color: control.palette.toolTipBase
        border.color: control.palette.toolTipText

        Rectangle {
            z: -1
            x: 1; y: 1
            width: parent.width
            height: parent.height
            color: control.palette.shadow
            opacity: 0.5
        }
    }
}
