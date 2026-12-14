// Chimera's Pre-Compiled Modules (Tools), laid out as its form: how many
// games have compiled code and what removing costs at the top, a row a game
// with a box to tick (Game, Compiled by, When, Modules, Size; a game nothing
// can name greyed, one missing pieces in the error colour), what the row
// picked means under it, and Remove (with what it frees), Open folder and
// Close. Removing costs the minutes to compile a game again, never work.
// Layout and bindings only, over the precompiled view model.
import QtQuick
import QtQuick.Controls
import ChimeraDialogs
import QtQuick.Layouts

ApplicationWindow {
    id: win
    objectName: "precompiledWindow"
    required property QtObject vm
    property var themeColor: (role, fallback) => fallback
    title: qsTrId("precompiled_modules.pre_compiled_modules")
    width: 900
    height: 460
    // as wide as its widest row of buttons and boxes needs, in any language (issue 507)
    minimumWidth: Math.max(620, buttonRow.implicitWidth + 16)
    minimumHeight: 340
    readonly property var widths: [300, 180, 150, 80, 100]
    // with the tick box's
    readonly property real columnsWidth: 22 + win.widths.reduce((sum, w) => sum + w, 0)
    // the games ticked by their folders, and the one picked
    property var ticked: ({})
    property string picked: ""
    onVisibleChanged: if (visible) { win.vm.run("refresh"); win.ticked = {}; win.picked = "" }
    // the places in the list of the games ticked
    function tickedPlaces() {
        const out = []
        for (let i = 0; i < list.count; i++) { const it = list.itemAtIndex(i); if (it && win.ticked[it.folder]) out.push(i) }
        return out.join(",")
    }
    readonly property string tickedSize: Object.keys(win.ticked).length === 0 ? "" : (win.vm.run("sizeOf", [win.tickedPlaces()]) || "")

    MessageDialog {
        id: removeAsk
        title: qsTrId("precompiled_modules.pre_compiled_modules")
        property string places: ""
        property string what: ""
        text: qsTrId("precompiled_modules.remove_will_be_freed_each_game").arg(removeAsk.what).arg(win.tickedSize)
        buttons: MessageDialog.Yes | MessageDialog.No
        onButtonClicked: (button) => { if (button === MessageDialog.Yes) { win.vm.run("remove", [removeAsk.places]); win.ticked = {} } }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 6
        Label { text: win.vm.header; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.preferredHeight: 36 }
        Rectangle {
            id: listBox
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: palette.base
            border.color: palette.mid
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 1
                spacing: 0
                // the headings, which move sideways with the rows (issue 796)
                Item {
                    Layout.fillWidth: true
                    implicitHeight: gameHeadings.implicitHeight
                    clip: true
                    Row {
                        id: gameHeadings
                        objectName: "precompiledHeadings"
                        x: -list.contentX
                        Repeater {
                            model: [qsTrId("precompiled_modules.game"), qsTrId("precompiled_modules.compiled_by"), qsTrId("precompiled_modules.when"), qsTrId("precompiled_modules.modules"), qsTrId("common.size")]
                            delegate: Label {
                                required property int index
                                required property string modelData
                                text: modelData
                                width: win.widths[index] + (index === 0 ? 22 : 0)
                                leftPadding: 4; topPadding: 2; bottomPadding: 2
                                horizontalAlignment: index >= 3 ? Text.AlignRight : Text.AlignLeft
                                rightPadding: index >= 3 ? 4 : 0
                                background: Rectangle { color: palette.button; border.color: palette.mid }
                            }
                        }
                    }
                }
                ListView {
                    boundsBehavior: Flickable.StopAtBounds
                    id: list
                    objectName: "precompiledList"
                    // what its rows lie on, drawn under its scroll bars: rows pass under the bar along the bottom (issue 826)
                    readonly property color underBars: listBox.color
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: win.vm.rows("games")
                    ScrollBar.vertical: ScrollBar { id: gameBar }
                    // the rows end where the scroll bar begins while it is shown, not under it (issue 724)
                    readonly property real rowWidth: width - (gameBar.visible ? gameBar.width : 0)
                    // columns wider than the list: a scroll bar along the bottom, and the rows as wide as the
                    // columns; the last row scrolls above that bar, and the last column out from under the bar
                    // down the side (issue 796). How far it scrolls, and whether that bar is there, go by the
                    // list's width less the side bar's width, whether that bar shows or not: going by whether it
                    // shows, which hangs on the scrolling room, was a binding loop
                    contentWidth: Math.max(win.columnsWidth, width - gameBar.width)
                    flickableDirection: Flickable.AutoFlickIfNeeded
                    ScrollBar.horizontal: ScrollBar { id: gameAcross; objectName: "precompiledAcross"; policy: win.columnsWidth > list.width - gameBar.width + 0.5 ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff }
                    bottomMargin: gameAcross.visible ? gameAcross.height : 0
                    rightMargin: gameBar.width
                    delegate: Rectangle {
                        id: row
                        required property int index
                        required property string name
                        required property string by
                        required property string when
                        required property string modulesText
                        required property string sizeShown
                        required property string folder
                        required property string note
                        required property string look
                        width: Math.max(win.columnsWidth, list.rowWidth)
                        height: 22
                        readonly property bool isPicked: row.folder === win.picked
                        color: isPicked ? palette.highlight : "transparent"
                        readonly property color ink: isPicked ? palette.highlightedText
                            : row.look === "grey" ? palette.mid
                            : row.look === "error" ? win.themeColor("AccentError", "#c62828") : palette.text
                        Row {
                            anchors.verticalCenter: parent.verticalCenter
                            CheckBox {
                                checked: win.ticked[row.folder] === true
                                onClicked: { const now = Object.assign({}, win.ticked); if (checked) now[row.folder] = true; else delete now[row.folder]; win.ticked = now }
                                padding: 0
                                width: 22
                            }
                            Label { text: row.name; color: row.ink; width: win.widths[0]; leftPadding: 2; elide: Text.ElideRight }
                            Label { text: row.by; color: row.ink; width: win.widths[1]; leftPadding: 4; elide: Text.ElideRight }
                            Label { text: row.when; color: row.ink; width: win.widths[2]; leftPadding: 4 }
                            Label { text: row.modulesText; color: row.ink; width: win.widths[3]; horizontalAlignment: Text.AlignRight; rightPadding: 4 }
                            Label { text: row.sizeShown; color: row.ink; width: win.widths[4]; horizontalAlignment: Text.AlignRight; rightPadding: 4 }
                        }
                        TapHandler { onTapped: { win.picked = row.folder; detail.text = row.note } }
                    }
                }
            }
        }
        Label { id: detail; wrapMode: Text.WordWrap; Layout.fillWidth: true; Layout.preferredHeight: 34 }
        RowLayout {
            id: buttonRow
            Layout.fillWidth: true
            Button {
                text: win.tickedSize === "" ? qsTrId("common.remove_mnemonic") : qsTrId("precompiled_modules.remove").arg(win.tickedSize)
                Layout.preferredWidth: 150
                enabled: Object.keys(win.ticked).length > 0
                onClicked: {
                    const places = win.tickedPlaces()
                    const n = places.split(",").filter(s => s !== "").length
                    removeAsk.places = places
                    removeAsk.what = n === 1 ? (list.itemAtIndex(parseInt(places)) ? list.itemAtIndex(parseInt(places)).name : "") : qsTrId("precompiled_modules.games_compiled_code").arg(n)
                    removeAsk.open()
                }
            }
            Button {
                text: qsTrId("precompiled_modules.open_folder"); Layout.preferredWidth: 150
                enabled: win.picked !== ""
                onClicked: Qt.openUrlExternally(localFiles.folderUrl(win.picked))
            }
            // Chimera's: how much memory one compile session is counted at
            Label { text: qsTrId("precompiled_modules.memory_per_compile_session_gb"); Layout.leftMargin: 12 }
            SpinBox {
                from: 1; to: 256
                value: win.vm.sessionGigabytes
                onValueModified: win.vm.sessionGigabytes = value
                Layout.preferredWidth: 90
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: qsTrId("precompiled_modules.how_much_memory_one_compile_session")
            }
            Label { text: win.vm.error !== "" ? win.vm.error : win.vm.status; color: win.vm.error !== "" ? win.themeColor("AccentError", "#b00020") : palette.text; Layout.fillWidth: true; elide: Text.ElideRight }
            Button { text: qsTrId("common.close_mnemonic"); Layout.preferredWidth: 150; onClicked: win.close() }
        }
    }
}
