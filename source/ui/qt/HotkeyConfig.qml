// Chimera's Configure Hotkeys: Find at the top, a tab a group of actions
// (General, Movie, Tools, RAM Search, TAStudio, in Chimera's order), each
// action's name and its box down columns, and along the bottom the tips,
// Auto Tab, Misc... (Restore Defaults, Restore Current Tab Defaults, Clear
// All, Clear Current Tab), Save and Cancel. The window works on a copy:
// Save keeps it; Cancel, or closing the window, lets it go. Layout and
// bindings only, over the hotkeys view model.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: win
    objectName: "hotkeyConfigWindow"
    required property QtObject hotkeys
    required property QtObject keyNamer
    required property QtObject session
    property Window mainWindow: null
    property var themeColor: (role, fallback) => fallback
    title: qsTrId("hotkey_config.configure_hotkeys")
    // wide enough for three whole columns of names and boxes, as it showed
    // before the names were shown whole, unless the screen is narrower; a tab
    // with more columns than room scrolls sideways (issue 825)
    // unless the screen is narrower: the screen it is on, not the whole desktop,
    // which with two monitors is both
    width: Math.max(win.minimumWidth, Math.min(win.threeColumnsWidth, Math.min(Screen.width, Screen.desktopAvailableWidth) - 16))
    height: 463
    // never narrower than its Find row and the row along the bottom need, in any language
    // (as the Firmware window, issue 507): in German they ran past the window's edge. The
    // tips wrap onto more lines when there is no room, so only some 240 pixels of them
    // count: going by their whole width made the least width up to 1,193 pixels, wider
    // than some screens, and Save and Cancel were off a laptop's screen
    minimumWidth: Math.max(783, findRow.implicitWidth + 24, buttonRow.implicitWidth - tipsFlow.Layout.preferredWidth + 240 + 24)
    minimumHeight: 463
    modality: Qt.platform.os === "osx" ? Qt.WindowModal : Qt.ApplicationModal // a sheet on a Mac, which keeps an application-modal window over other apps (#541)
    transientParent: win.mainWindow

    readonly property var groups: JSON.parse(win.hotkeys.groups)
    // a column of a tab: the names as wide as the widest of every tab's, a
    // small gap, the box, and room before the next column; the same in every
    // tab, so the boxes stand in the same place in each (issue 825)
    readonly property real columnWidth: names.width + 6 + 120 + 10
    // three columns, with the window's margins, the tab's own padding and
    // spacing, and the room the tab keeps for its bar down the side
    readonly property real threeColumnsWidth: Math.ceil(24 + 6 + 3 * win.columnWidth + 2 + sideBar.implicitWidth)
    readonly property var groupKeys: JSON.parse(win.hotkeys.groupKeys)

    onVisibleChanged: {
        // the pads looked at while it is open, so a binding shows what the pad in use prints
        win.session.run("watchPads", [visible])
        if (visible) {
            win.hotkeys.run("edit")
            tabs.currentIndex = 0
            search.text = ""
        } else {
            win.session.run("stopCatchPad")
            if (win.hotkeys.editing) win.hotkeys.run("cancel")
        }
    }

    // Find: the action named goes to its tab, its box taking the next key
    function findAction(text) {
        const found = win.hotkeys.run("find", [text])
        if (!found) return false
        const hit = JSON.parse(found)
        const tab = win.groups.indexOf(hit.group)
        if (tab < 0) return false
        tabs.currentIndex = tab
        const page = pages.itemAt(tab)
        if (page) page.focusAction(hit.action)
        return true
    }

    // an action's name, as its tab shows it
    component ActionName: Label {
        required property string labelKey
        required property string labelNumber
        text: labelNumber !== "" ? qsTrId(labelKey).arg(labelNumber) : qsTrId(labelKey)
        topPadding: 4
    }

    // a tab's actions: a name and its box, down columns, more columns as needed
    component HotkeyPage: ScrollView {
        id: page
        required property string group
        // built only for the tab shown while the window is open: every tab
        // building every action's box made opening and closing take over a
        // second (issue 388)
        readonly property bool built: win.visible && page.StackLayout.isCurrentItem
        clip: true
        contentWidth: flow.width
        contentHeight: availableHeight
        function focusAfter(at) {
            const n = entries.count
            for (let k = 1; k <= n; k++) {
                const item = entries.itemAt((at + k) % n)
                if (item && item.visible) { item.focusBox(); return }
            }
        }
        function focusAction(name) {
            for (let i = 0; i < entries.count; i++) {
                const item = entries.itemAt(i)
                if (item && item.visible && item.action === name) { item.focusBox(); return }
            }
        }
        Flow {
            id: flow
            flow: Flow.TopToBottom
            topPadding: 10
            leftPadding: 6
            height: Math.max(24, page.availableHeight - 21)
            spacing: 1
            Repeater {
                id: entries
                model: page.built ? win.hotkeys.rows("hotkeys") : null
                // and of its rows only this tab's actions get a box
                delegate: Loader {
                    id: entry
                    required property int index
                    required property string group
                    required property string action
                    required property string keys
                    required property string labelKey
                    required property string labelNumber
                    active: entry.group === page.group
                    visible: active
                    function focusBox() { if (entry.item) entry.item.focusBox() }
                    // the names as wide as the widest, a small gap, the box,
                    // and room before the next column: every name whole and
                    // the boxes in line (issue 825)
                    sourceComponent: Row {
                        objectName: "hotkeyEntry"
                        height: 23
                        spacing: 6
                        rightPadding: 10
                        function focusBox() { box.focusField() }
                        ActionName {
                            objectName: "hotkeyName"
                            labelKey: entry.labelKey
                            labelNumber: entry.labelNumber
                            width: names.width
                        }
                        BindingBox {
                            id: box
                            width: 120
                            keys: entry.keys
                            session: win.session
                            keyNamer: win.keyNamer
                            themeColor: win.themeColor
                            combination: true
                            press: (name) => win.hotkeys.run("press", [entry.action, name])
                            special: (name) => win.hotkeys.run("special", [entry.action, name])
                            next: () => page.focusAfter(entry.index)
                        }
                    }
                }
            }
            // what Chimera says at the end of the TAStudio tab
            Label {
                objectName: "hotkeyNote"
                visible: page.group === "TAStudio"
                width: 240
                wrapMode: Text.WordWrap
                topPadding: 4
                text: qsTrId("hotkey_config.save_states_hotkeys_operate_with_branche")
            }
        }
    }

    // a scroll bar down a tab's side, not shown: how much room a tab keeps for one
    ScrollBar { id: sideBar; objectName: "hotkeySideBar"; orientation: Qt.Vertical; visible: false }
    // every action's name, not shown: it measures how wide the names' column
    // must be, in the language and font in use, before the window shows, as
    // its width needs it. Names only: the boxes are built for the tab shown
    // (issue 388)
    Column {
        id: names
        visible: false
        Repeater {
            model: win.hotkeys.rows("hotkeys")
            delegate: ActionName {}
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        anchors.topMargin: 6
        spacing: 4
        RowLayout {
            id: findRow
            objectName: "hotkeyFindRow"
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            Label { text: qsTrId("hotkey_config.find") }
            TextField {
                id: search
                objectName: "hotkeySearch"
                Layout.preferredWidth: 149
                // Chimera's suggestions: the names that start with what is typed
                readonly property var suggestions: JSON.parse(win.hotkeys.run("suggest", [search.text]) || "[]")
                onTextEdited: if (search.suggestions.length > 0 && search.activeFocus) suggestionsPopup.open(); else suggestionsPopup.close()
                Keys.onPressed: (event) => {
                    if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter && event.key !== Qt.Key_Tab) return
                    event.accepted = true
                    suggestionsPopup.close()
                    if (!win.findAction(search.text) && search.suggestions.length > 0) {
                        search.text = search.suggestions[0].label
                        win.findAction(search.text)
                    }
                }
                Popup {
                    id: suggestionsPopup
                    y: search.height
                    width: Math.max(search.width, 200)
                    padding: 1
                    contentItem: ListView {
                        boundsBehavior: Flickable.StopAtBounds
                        implicitHeight: Math.min(contentHeight, 200)
                        clip: true
                        model: search.suggestions
                        delegate: ItemDelegate {
                            required property var modelData
                            width: ListView.view.width
                            text: modelData.label
                            padding: 3
                            onClicked: { suggestionsPopup.close(); search.text = modelData.label; win.findAction(modelData.action) }
                        }
                    }
                }
            }
        }
        TabBar {
            id: tabs
            objectName: "hotkeyTabs"
            Layout.fillWidth: true
            Repeater {
                model: win.groups
                delegate: TabButton { required property int index; text: qsTrId(win.groupKeys[index]); width: implicitWidth }
            }
        }
        Frame {
            Layout.fillWidth: true
            Layout.fillHeight: true
            padding: 0
            StackLayout {
                anchors.fill: parent
                currentIndex: tabs.currentIndex
                Repeater {
                    id: pages
                    model: win.groups
                    delegate: HotkeyPage { required property string modelData; group: modelData }
                }
            }
        }
        RowLayout {
            id: buttonRow
            objectName: "hotkeyButtonRow"
            Layout.fillWidth: true
            spacing: 6
            // the tips' first line in line with the buttons' words, however many lines they take
            Label {
                id: tipsHeading
                text: qsTrId("hotkey_config.tips")
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: Math.max(0, (saveButton.implicitHeight - tipsHeading.implicitHeight) / 2)
            }
            // the two tips on one line when there is room, else each on its own,
            // and wrapped onto more lines when one is wider than the room
            Flow {
                id: tipsFlow
                objectName: "hotkeyTips"
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: tipsHeading.Layout.topMargin
                Layout.preferredWidth: firstTip.implicitWidth + spacing + secondTip.implicitWidth
                spacing: 6
                Label { id: firstTip; objectName: "hotkeyTip"; width: Math.min(implicitWidth, tipsFlow.width); wrapMode: Text.WordWrap; text: qsTrId("hotkey_config.escape_clears_a_key_mapping") }
                Label { id: secondTip; objectName: "hotkeyTip"; width: Math.min(implicitWidth, tipsFlow.width); wrapMode: Text.WordWrap; text: qsTrId("hotkey_config.disable_auto_tab_to_multiply_bind") }
            }
            CheckBox {
                text: qsTrId("hotkey_config.auto_tab")
                checked: win.hotkeys.autoTab
                onToggled: win.hotkeys.autoTab = checked
            }
            Button {
                text: qsTrId("hotkey_config.misc")
                Layout.preferredWidth: Math.max(60, implicitContentWidth + leftPadding + rightPadding)
                onClicked: miscMenu.popup()
                Menu {
                    delegate: MenuEntry {}
                    id: miscMenu
                    MenuItem { text: qsTrId("common.restore_defaults"); onTriggered: win.hotkeys.run("defaults") }
                    MenuItem { text: qsTrId("hotkey_config.restore_current_tab_defaults"); onTriggered: win.hotkeys.run("defaults", [win.groups[tabs.currentIndex]]) }
                    MenuItem { text: qsTrId("hotkey_config.clear_all"); onTriggered: win.hotkeys.run("clear") }
                    MenuItem { text: qsTrId("hotkey_config.clear_current_tab"); onTriggered: win.hotkeys.run("clear", [win.groups[tabs.currentIndex]]) }
                }
            }
            Button { id: saveButton; text: qsTrId("common.save"); Layout.preferredWidth: Math.max(60, implicitContentWidth + leftPadding + rightPadding); onClicked: { win.hotkeys.run("save"); win.close() } }
            Button { text: qsTrId("common.cancel_mnemonic"); Layout.preferredWidth: Math.max(60, implicitContentWidth + leftPadding + rightPadding); onClicked: win.close() }
        }
    }
}
