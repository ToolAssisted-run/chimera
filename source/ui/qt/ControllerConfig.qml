// Chimera's Controller Config: Normal Controls, Autofire Controls and Analog
// Controls in tabs (inside each, a tab a player when there is more than
// one), the picture of the controller the package ships beside them, and
// along the bottom the tips, Auto Tab, Misc... (Load Defaults, Clear), Save
// and Cancel. The window works on a copy: Save keeps it; Cancel, or closing
// the window, lets it go. A box takes the next key or gamepad input pressed
// while it has the focus; its arrow gives the bindings a key cannot
// (Escape, the pointer's buttons). The box at a control's left shows it as
// a column in TAStudio, and the row under the controls shows or hides a
// tab's at once (issue 391: this took the place of TAStudio's Columns menu).
// Layout and bindings only, over the controls view model.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: win
    objectName: "controllerConfigWindow"
    required property QtObject controls
    required property QtObject keyNamer
    required property QtObject session
    property Window mainWindow: null
    // the window that opened it, when not the main one (TAStudio's Columns), for it to sit over
    property Window over: null
    property var themeColor: (role, fallback) => fallback
    title: win.controls.title
    // wide enough for the tabs, analog controls and side column (issue 877),
    // clamped to the screen; never narrower than the bottom row needs in any language
    readonly property real desiredLeftWidth: Math.ceil(Math.max(
        560,
        kinds.contentWidth + 12,
        win.axisGroups.length > 0 ? win.analogContentWidth + sideBar.implicitWidth + 10 : 0
    ))
    readonly property real desiredWidth: Math.ceil(Math.max(
        932,
        24 + desiredLeftWidth + (sideColumn.visible ? 6 + sideColumn.Layout.preferredWidth : 0)
    ))
    width: Math.max(win.minimumWidth, Math.min(win.desiredWidth, Math.min(Screen.width, Screen.desktopAvailableWidth) - 16))
    height: 572
    minimumWidth: Math.max(780, Math.ceil(buttonRow.implicitWidth - tipsFlow.Layout.preferredWidth + 240 + 24))
    minimumHeight: 572
    modality: Qt.platform.os === "osx" ? Qt.WindowModal : Qt.ApplicationModal // a sheet on a Mac, which keeps an application-modal window over other apps (#541)
    transientParent: win.over !== null ? win.over : win.mainWindow

    readonly property var buttonGroups: JSON.parse(win.controls.buttonGroups)
    readonly property var axisGroups: JSON.parse(win.controls.axisGroups)
    // the analog control catching an axis (-1: none)
    property int axisCatch: -1

    // measured sizes for Analog Controls in the active language and font, so the
    // window opens wide enough before the Analog Controls tab is even clicked (issue 877)
    readonly property int analogBoxWidth: 165
    readonly property int analogNameWidth: Math.ceil(Math.max(112, analogNameMeasure.implicitWidth))
    readonly property int sliderLabelWidth: Math.ceil(sliderLabelMeasure.implicitWidth)
    readonly property int bindButtonWidth: Math.ceil(Math.max(75, sampleBind.implicitWidth, sampleCancel.implicitWidth))
    readonly property int unbindButtonWidth: Math.ceil(Math.max(75, sampleUnbind.implicitWidth))
    readonly property int flipButtonWidth: Math.ceil(Math.max(75, sampleFlip.implicitWidth))
    readonly property int analogRightWidth: Math.ceil(Math.max(
        bindButtonWidth + 6 + unbindButtonWidth + 6 + flipButtonWidth,
        sliderLabelWidth + 6 + 150
    ))
    readonly property int analogContentWidth: analogBoxWidth + 6 + analogNameWidth + 6 + analogRightWidth + 8

    function fitWidth() {
        const screenRoom = Math.min(Screen.width, Screen.desktopAvailableWidth) - 16
        win.width = Math.max(win.minimumWidth, Math.min(win.desiredWidth, screenRoom))
    }

    onVisibleChanged: {
        // the pads looked at while it is open, so a binding shows what the pad in use prints
        win.session.run("watchPads", [visible])
        if (visible) {
            win.controls.run("edit")
            kinds.currentIndex = 0
            win.fitWidth()
        } else {
            win.stopCatching()
            if (win.controls.editing) win.controls.run("cancel")
            win.over = null
        }
    }
    onDesiredWidthChanged: if (win.visible) Qt.callLater(win.fitWidth)
    function stopCatching() {
        win.axisCatch = -1
        win.session.run("stopCatchPad")
    }
    function save() {
        win.controls.run("save")
        win.close()
    }

    // a gamepad axis moved, for the analog control catching one
    Connections {
        target: win.session
        enabled: win.axisCatch >= 0
        function onCaughtPadChanged() {
            if (win.session.caughtPad === "") return
            win.controls.run("caught", [win.axisCatch, win.session.caughtPad])
            win.axisCatch = -1
        }
    }
    // the pointer moved far enough over the window while an axis is caught: the pointer's axis, as Chimera's
    property point lastPointer: Qt.point(-1, -1)
    property real pointerMovedX: 0
    property real pointerMovedY: 0
    HoverHandler {
        onPointChanged: {
            const p = point.position
            if (win.axisCatch >= 0 && win.lastPointer.x >= 0) {
                win.pointerMovedX += 50 * Math.abs(p.x - win.lastPointer.x)
                win.pointerMovedY += 50 * Math.abs(p.y - win.lastPointer.y)
                const caught = win.pointerMovedX >= 20000 ? "WMouse X" : win.pointerMovedY >= 20000 ? "WMouse Y" : ""
                if (caught !== "") {
                    // the pointer's axis again: where it is, or how far it moves, as Chimera's toggles them
                    win.controls.run("caught", [win.axisCatch, caught])
                    win.stopCatching()
                }
            }
            win.lastPointer = p
        }
    }
    onAxisCatchChanged: { win.pointerMovedX = 0; win.pointerMovedY = 0 }

    // one player's buttons (or every button): boxes down a column, a label to the right of each, more columns as needed
    component KeyPanel: ScrollView {
        id: panel
        required property string table
        required property string group
        property bool everyGroup: false
        clip: true
        contentWidth: flow.width + 6
        contentHeight: availableHeight
        readonly property var model: win.controls.rows(panel.table === "autofire" ? "autofire" : "buttons")
        // exact width of the longest shown button name in this tab, in the active font
        property real labelWidth: 0
        function shownHere(group) { return panel.everyGroup || group === panel.group }
        function focusAfter(at) {
            const n = boxes.count
            for (let k = 1; k <= n; k++) {
                const item = boxes.itemAt((at + k) % n)
                if (item && item.visible) { item.focusField(); return }
            }
        }
        Flow {
            id: flow
            flow: Flow.TopToBottom
            height: Math.max(23, panel.availableHeight - bottomBar.implicitHeight - 6)
            spacing: 1
            Repeater {
                id: boxes
                model: panel.model
                delegate: Row {
                    id: entry
                    required property int index
                    required property string shown
                    required property string group
                    required property string keys
                    required property string button
                    required property bool column
                    required property bool hasColumn
                    // a control the running machine lacks is not listed (issue 677)
                    visible: panel.shownHere(entry.group) && entry.hasColumn
                    spacing: 5
                    function focusField() { entryBox.focusField() }
                    // a column in TAStudio (the buttons' tab only: autofire is the same buttons)
                    CheckBox {
                        visible: panel.table === "normal"
                        enabled: entry.hasColumn
                        opacity: entry.hasColumn ? 1 : 0
                        padding: 0
                        topPadding: 2
                        checked: entry.column
                        focusPolicy: Qt.NoFocus
                        onClicked: win.controls.run("showColumn", [entry.button, checked])
                        ToolTip.visible: hovered
                        ToolTip.delay: 500
                        ToolTip.text: qsTrId("controller_config.a_column_in_tastudio")
                    }
                    BindingBox {
                        id: entryBox
                        // room for a key and a pad's control ("X1 LeftThumbX Axis"), cut off at 170 (issue 677)
                        width: 210
                        keys: entry.keys
                        session: win.session
                        keyNamer: win.keyNamer
                        themeColor: win.themeColor
                        press: (name) => win.controls.run("press", [panel.table, entry.index, name])
                        special: (name) => win.controls.run("special", [panel.table, entry.index, name])
                        wheel: panel.table !== "autofire"
                        next: () => panel.focusAfter(entry.index)
                    }
                    Label {
                        id: entryLabel
                        text: entry.shown
                        width: Math.max(panel.labelWidth, Math.ceil(implicitWidth)) + 6
                        topPadding: 3
                        onImplicitWidthChanged: if (entry.visible) panel.labelWidth = Math.max(panel.labelWidth, Math.ceil(implicitWidth))
                        Component.onCompleted: if (entry.visible) panel.labelWidth = Math.max(panel.labelWidth, Math.ceil(implicitWidth))
                    }
                }
            }
        }
    }

    // one player's analog controls: a three-row block each, one under another
    component AnalogPanel: ScrollView {
        id: apanel
        required property string group
        property bool everyGroup: false
        clip: true
        contentWidth: analogWrap.implicitWidth
        contentHeight: analogWrap.implicitHeight
        Item {
            id: analogWrap
            implicitWidth: analogCol.implicitWidth + 8
            implicitHeight: analogCol.implicitHeight + 8
            width: implicitWidth
            height: implicitHeight
            ColumnLayout {
                id: analogCol
                x: 4
                y: 4
                spacing: 6
                Repeater {
                    model: win.controls.rows("analog")
                    delegate: GridLayout {
                        id: bind
                        required property int index
                        required property string axis
                        required property string group
                        required property string value
                        required property double mult
                        required property double deadzone
                        required property string positive
                        required property string negative
                        required property bool column
                        required property bool hasColumn
                        // a control the running machine lacks is not listed (issue 677)
                        visible: (apanel.everyGroup || bind.group === apanel.group) && bind.hasColumn
                        columns: 3
                        columnSpacing: 6
                        rowSpacing: 4
                        // row 0: the axis bound, the control's name, Bind! / Unbind! / Flip Axis
                        TextField {
                            text: bind.value; readOnly: true; padding: 2
                            Layout.preferredWidth: win.analogBoxWidth; Layout.preferredHeight: 23
                            onTextChanged: cursorPosition = 0
                            Component.onCompleted: cursorPosition = 0
                        }
                        // the box: a column in TAStudio
                        RowLayout {
                            spacing: 4
                            Layout.preferredWidth: win.analogNameWidth
                            CheckBox {
                                enabled: bind.hasColumn
                                opacity: bind.hasColumn ? 1 : 0
                                padding: 0
                                checked: bind.column
                                focusPolicy: Qt.NoFocus
                                onClicked: win.controls.run("showColumn", [bind.axis, checked])
                                ToolTip.visible: hovered
                                ToolTip.delay: 500
                                ToolTip.text: qsTrId("controller_config.a_column_in_tastudio")
                            }
                            Label { text: bind.axis; Layout.fillWidth: true }
                        }
                        RowLayout {
                            spacing: 6
                            Layout.preferredWidth: win.analogRightWidth
                            Button {
                                text: win.axisCatch === bind.index ? qsTrId("controller_config.cancel") : qsTrId("controller_config.bind")
                                Layout.preferredWidth: win.bindButtonWidth
                                onClicked: {
                                    if (win.axisCatch === bind.index) { win.stopCatching(); return }
                                    win.axisCatch = bind.index
                                    win.session.run("catchAxis")
                                }
                            }
                            Button { text: qsTrId("controller_config.unbind"); Layout.preferredWidth: win.unbindButtonWidth; onClicked: win.controls.run("unbind", [bind.index]) }
                            Button { text: qsTrId("controller_config.flip_axis"); Layout.preferredWidth: win.flipButtonWidth; onClicked: win.controls.run("flip", [bind.index]) }
                            Item { Layout.fillWidth: true }
                        }
                        // row 1: the key pushing it up, and the sensitivity
                        BindingBox {
                            keys: bind.positive; session: win.session; keyNamer: win.keyNamer; themeColor: win.themeColor
                            press: (name) => win.controls.run("press", ["positive", bind.index, name])
                            special: (name) => win.controls.run("special", ["positive", bind.index, name])
                            wheel: true
                            Layout.preferredWidth: win.analogBoxWidth
                        }
                        Label { text: bind.axis + "+"; Layout.preferredWidth: win.analogNameWidth }
                        RowLayout {
                            spacing: 6
                            Layout.preferredWidth: win.analogRightWidth
                            Label { text: qsTrId("controller_config.sensitivity").arg(Math.round(bind.mult * 100)); Layout.preferredWidth: win.sliderLabelWidth }
                            Slider {
                                Layout.minimumWidth: 120
                                Layout.preferredWidth: 150
                                Layout.fillWidth: true
                                from: -40; to: 40; stepSize: 1; snapMode: Slider.SnapAlways
                                value: Math.round(bind.mult * 20)
                                onMoved: win.controls.run("setAnalog", [bind.index, "mult", value / 20])
                            }
                        }
                        // row 2: the key pushing it down, and the dead zone
                        BindingBox {
                            keys: bind.negative; session: win.session; keyNamer: win.keyNamer; themeColor: win.themeColor
                            press: (name) => win.controls.run("press", ["negative", bind.index, name])
                            special: (name) => win.controls.run("special", ["negative", bind.index, name])
                            wheel: true
                            Layout.preferredWidth: win.analogBoxWidth
                        }
                        Label { text: bind.axis + "-"; Layout.preferredWidth: win.analogNameWidth }
                        RowLayout {
                            spacing: 6
                            Layout.preferredWidth: win.analogRightWidth
                            Label { text: qsTrId("controller_config.deadzone").arg(Math.round(bind.deadzone * 100)); Layout.preferredWidth: win.sliderLabelWidth }
                            Slider {
                                Layout.minimumWidth: 120
                                Layout.preferredWidth: 150
                                Layout.fillWidth: true
                                from: 0; to: 25; stepSize: 1; snapMode: Slider.SnapAlways
                                value: Math.round(bind.deadzone * 50)
                                onMoved: win.controls.run("setAnalog", [bind.index, "deadzone", value / 50])
                            }
                        }
                    }
                }
            }
        }
    }

    // off-screen measurement items (never shown): exact widths in the active font and language
    ScrollBar { id: sideBar; orientation: Qt.Vertical; visible: false }
    ScrollBar { id: bottomBar; orientation: Qt.Horizontal; visible: false }
    CheckBox { id: checkSample; padding: 0; visible: false }
    Button { id: sampleBind; text: qsTrId("controller_config.bind"); visible: false }
    Button { id: sampleCancel; text: qsTrId("controller_config.cancel"); visible: false }
    Button { id: sampleUnbind; text: qsTrId("controller_config.unbind"); visible: false }
    Button { id: sampleFlip; text: qsTrId("controller_config.flip_axis"); visible: false }
    Column {
        id: sliderLabelMeasure
        visible: false
        Label { text: qsTrId("controller_config.sensitivity").arg(-200) }
        Label { text: qsTrId("controller_config.deadzone").arg(100) }
    }
    Column {
        id: analogNameMeasure
        visible: false
        Repeater {
            model: win.controls.rows("analog")
            delegate: Column {
                id: axisSample
                required property string axis
                required property bool hasColumn
                visible: hasColumn
                Row {
                    spacing: 4
                    Item { width: checkSample.implicitWidth; height: 1 }
                    Label { text: axisSample.axis }
                }
                Label { text: axisSample.axis + "+" }
                Label { text: axisSample.axis + "-" }
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 6
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 6
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0
                TabBar {
                    id: kinds
                    objectName: "controllerKindTabs"
                    clip: true
                    Layout.fillWidth: true
                    TabButton { text: qsTrId("controller_config.normal_controls"); width: implicitWidth }
                    TabButton { text: qsTrId("controller_config.autofire_controls"); width: implicitWidth }
                    // Chimera leaves the tab out for a controller with no analog controls
                    TabButton { text: qsTrId("controller_config.analog_controls"); width: visible ? implicitWidth : 0; visible: win.axisGroups.length > 0 }
                }
                StackLayout {
                    currentIndex: kinds.currentIndex
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Repeater {
                        model: ["normal", "autofire", "analog"]
                        delegate: Frame {
                            id: kind
                            required property int index
                            required property string modelData
                            readonly property var groups: kind.modelData === "analog" ? win.axisGroups : win.buttonGroups
                            padding: 3
                            ColumnLayout {
                                anchors.fill: parent
                                spacing: 0
                                // what the boxes do, above them (issue 418), and TAStudio's columns of a tab shown or hidden at once
                                RowLayout {
                                    visible: kind.modelData !== "autofire"
                                    Layout.fillWidth: true
                                    Layout.bottomMargin: 4
                                    spacing: 6
                                    function showAll(shown) {
                                        win.controls.run("showColumns", [kind.modelData === "analog" ? "analog" : "buttons",
                                            kind.groups.length > 1 ? kind.groups[groupTabs.currentIndex] : "", shown])
                                    }
                                    Label {
                                        text: win.controls.columnsRoll > 0 ? qsTrId("controller_config.ticked_box_column_roll").arg(win.controls.columnsRoll)
                                                                           : qsTrId("controller_config.ticked_box_column")
                                        wrapMode: Text.Wrap
                                        Layout.fillWidth: true
                                    }
                                    Button {
                                        objectName: "showAllColumns"
                                        text: qsTrId("controller_config.show_all")
                                        Layout.preferredWidth: Math.max(75, Math.ceil(implicitContentWidth + leftPadding + rightPadding))
                                        onClicked: parent.showAll(true)
                                    }
                                    Button {
                                        objectName: "hideAllColumns"
                                        text: qsTrId("controller_config.hide_all")
                                        Layout.preferredWidth: Math.max(75, Math.ceil(implicitContentWidth + leftPadding + rightPadding))
                                        onClicked: parent.showAll(false)
                                    }
                                }
                                // a tab a player when there is more than one, as Chimera's; arrow buttons appear when many players overflow
                                RowLayout {
                                    visible: kind.groups.length > 1
                                    Layout.fillWidth: true
                                    spacing: 2
                                    ToolButton {
                                        visible: groupTabs.contentWidth > groupTabs.width + 1
                                        enabled: groupTabs.currentIndex > 0
                                        text: "<"
                                        padding: 2
                                        Layout.preferredWidth: 22
                                        onClicked: groupTabs.decrementCurrentIndex()
                                    }
                                    TabBar {
                                        id: groupTabs
                                        objectName: "controllerGroupTabs"
                                        clip: true
                                        Layout.minimumWidth: 0
                                        Layout.preferredWidth: 0
                                        Layout.fillWidth: true
                                        // Use a plain ListView without Fusion's 40px highlight margin (which
                                        // can shift tab 0 off the left edge when tabs resize or overflow) and
                                        // with a wide cacheBuffer so far-off tabs are laid out in order instead
                                        // of sitting unpositioned at x=0 on top of Player 1
                                        contentItem: ListView {
                                            model: groupTabs.contentModel
                                            currentIndex: groupTabs.currentIndex
                                            spacing: groupTabs.spacing
                                            orientation: ListView.Horizontal
                                            boundsBehavior: Flickable.StopAtBounds
                                            flickableDirection: Flickable.AutoFlickIfNeeded
                                            highlightMoveDuration: 0
                                            highlightRangeMode: ListView.NoHighlightRange
                                            cacheBuffer: 100000
                                        }
                                        function ensureCurrentVisible() {
                                            if (!contentItem) return
                                            if (currentIndex <= 0 || contentWidth <= width) contentItem.contentX = contentItem.originX
                                            else contentItem.positionViewAtIndex(currentIndex, ListView.Contain)
                                        }
                                        onVisibleChanged: if (visible) Qt.callLater(ensureCurrentVisible)
                                        onWidthChanged: Qt.callLater(ensureCurrentVisible)
                                        onContentWidthChanged: Qt.callLater(ensureCurrentVisible)
                                        onCountChanged: Qt.callLater(ensureCurrentVisible)
                                        onCurrentIndexChanged: Qt.callLater(ensureCurrentVisible)
                                        Repeater {
                                            model: kind.groups.length > 1 ? kind.groups : []
                                            // a group's identifier, "Player 2" or "Console", in the language in use
                                            delegate: TabButton {
                                                required property string modelData
                                                text: modelData.startsWith("Player ") ? qsTrId("controls.group_player").arg(modelData.substring(7)) : qsTrId("controls.group_console")
                                                width: implicitWidth
                                            }
                                        }
                                    }
                                    ToolButton {
                                        visible: groupTabs.contentWidth > groupTabs.width + 1
                                        enabled: groupTabs.currentIndex < groupTabs.count - 1
                                        text: ">"
                                        padding: 2
                                        Layout.preferredWidth: 22
                                        onClicked: groupTabs.incrementCurrentIndex()
                                    }
                                }
                                StackLayout {
                                    currentIndex: kind.groups.length > 1 ? groupTabs.currentIndex : 0
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    Repeater {
                                        model: kind.groups.length > 1 ? kind.groups : [""]
                                        delegate: Loader {
                                            id: page
                                            required property int index
                                            required property string modelData
                                            // only the page shown builds its boxes, while the window is open: every
                                            // player's page of every kind made about 700 of them for a Nintendo 64,
                                            // and opening, closing or a TAStudio column changed made them all again
                                            // (issues 438, 443)
                                            active: win.visible && kinds.currentIndex === kind.index
                                                && (kind.groups.length > 1 ? groupTabs.currentIndex === page.index : true)
                                            sourceComponent: kind.modelData === "analog" ? analogPage : keyPage
                                            Component { id: keyPage; KeyPanel { table: kind.modelData; group: page.modelData; everyGroup: kind.groups.length <= 1 } }
                                            Component { id: analogPage; AnalogPanel { group: page.modelData; everyGroup: kind.groups.length <= 1 } }
                                        }
                                    }
                                }
                                // Chimera's relative mouse sensitivity, for every control the pointer's movement moves
                                RowLayout {
                                    visible: kind.modelData === "analog"
                                    Layout.fillWidth: true
                                    Layout.topMargin: 4
                                    spacing: 6
                                    Label {
                                        text: qsTrId("controller_config.pointer_movement_rmouse_x_y_sensitivity")
                                        wrapMode: Text.WordWrap
                                        Layout.fillWidth: true
                                    }
                                    SpinBox {
                                        objectName: "mouseSensitivity"
                                        from: 1
                                        to: 1000
                                        stepSize: 10
                                        editable: true
                                        value: win.controls.mouseSensitivityCopy
                                        onValueModified: win.controls.mouseSensitivityCopy = value
                                    }
                                    Label { text: qsTrId("controller_config.text") }
                                }
                            }
                        }
                    }
                }
            }
            // the package's picture of the controller, and the gamepads open under it;
            // with neither the column is gone
            ColumnLayout {
                id: sideColumn
                readonly property var pads: JSON.parse(win.session.padModels)
                visible: win.controls.pictureShown > 0 || pads.length > 0
                Layout.preferredWidth: visible ? 334 : 0
                Layout.maximumWidth: 334
                Layout.fillHeight: true
                spacing: 6
                Image {
                    objectName: "controllerPicture"
                    visible: win.controls.pictureShown > 0
                    source: visible ? "image://controller/" + win.controls.pictureShown : ""
                    fillMode: Image.PreserveAspectFit
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.topMargin: 20
                    cache: false
                }
                Item { visible: win.controls.pictureShown <= 0; Layout.fillHeight: true }
                // each gamepad open: its face buttons swapped when its model reports them by
                // their letters, and the labels shown for them - what SDL says, or a layout
                // chosen for its model when SDL is wrong
                GroupBox {
                    title: qsTrId("controller_config.gamepads")
                    visible: sideColumn.pads.length > 0
                    Layout.fillWidth: true
                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        spacing: 10
                        Repeater {
                            model: sideColumn.pads
                            delegate: ColumnLayout {
                                id: padRow
                                required property var modelData
                                readonly property string chosen: JSON.parse(win.session.padLayouts)[padRow.modelData.model] || "auto"
                                readonly property bool swapped: JSON.parse(win.session.padSwapped).indexOf(padRow.modelData.model) >= 0
                                Layout.fillWidth: true
                                spacing: 2
                                Label {
                                    text: padRow.modelData.pad + "  " + padRow.modelData.name
                                    font.bold: true
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                                // a pad that reports its face buttons by their letters, so SDL has their places wrong
                                CheckBox {
                                    objectName: "padSwap"
                                    text: qsTrId("controller_config.swap_face_buttons")
                                    checked: padRow.swapped
                                    onToggled: win.session.run("setPadSwap", [padRow.modelData.model, checked])
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 500
                                    ToolTip.text: qsTrId("controller_config.swap_face_buttons_tip")
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    Label {
                                        text: qsTrId("controller_config.button_labels")
                                        wrapMode: Text.WordWrap
                                        Layout.fillWidth: true
                                    }
                                    ComboBox {
                                        objectName: "padLayout"
                                        textRole: "text"
                                        valueRole: "value"
                                        Layout.fillWidth: true
                                        readonly property var brands: ({ xbox: "Xbox", nintendo: "Nintendo", playstation: "PlayStation" })
                                        model: [
                                            { value: "auto", text: padRow.modelData.detected in brands
                                                ? qsTrId("controller_config.layout_automatic").arg(brands[padRow.modelData.detected])
                                                : qsTrId("controller_config.layout_automatic_unknown") },
                                            { value: "xbox", text: qsTrId("controller_config.layout_xbox") },
                                            { value: "nintendo", text: qsTrId("controller_config.layout_nintendo") },
                                            { value: "playstation", text: qsTrId("controller_config.layout_playstation") }
                                        ]
                                        // by the options' order: indexOfValue() is asked before the options are there, and gave none
                                        currentIndex: Math.max(0, ["auto", "xbox", "nintendo", "playstation"].indexOf(padRow.chosen))
                                        onActivated: win.session.run("setPadLayout", [padRow.modelData.model, currentValue])
                                        ToolTip.visible: hovered
                                        ToolTip.delay: 500
                                        ToolTip.text: qsTrId("controller_config.button_labels_tip")
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        RowLayout {
            id: buttonRow
            objectName: "controllerButtonRow"
            Layout.fillWidth: true
            spacing: 6
            // the tips' first line in line with the buttons' words, however many lines they take
            Label {
                id: tipsHeading
                text: qsTrId("controller_config.tips")
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: Math.max(0, (saveButton.implicitHeight - tipsHeading.implicitHeight) / 2)
            }
            Flow {
                id: tipsFlow
                objectName: "controllerTips"
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: tipsHeading.Layout.topMargin
                Layout.preferredWidth: firstTip.implicitWidth + spacing + secondTip.implicitWidth
                spacing: 6
                Label { id: firstTip; objectName: "controllerTip"; width: Math.min(implicitWidth, tipsFlow.width); wrapMode: Text.WordWrap; text: qsTrId("controller_config.escape_clears_a_key_mapping") }
                Label { id: secondTip; objectName: "controllerTip"; width: Math.min(implicitWidth, tipsFlow.width); wrapMode: Text.WordWrap; text: qsTrId("controller_config.disable_auto_tab_to_multiply_bind") }
            }
            CheckBox {
                text: qsTrId("controller_config.auto_tab")
                checked: win.controls.autoTab
                onToggled: win.controls.autoTab = checked
            }
            Button {
                text: qsTrId("controller_config.misc")
                Layout.preferredWidth: Math.max(75, Math.ceil(implicitContentWidth + leftPadding + rightPadding))
                onClicked: miscMenu.popup()
                Menu {
                    delegate: MenuEntry {}
                    id: miscMenu
                    MenuItem { text: qsTrId("controller_config.load_defaults"); onTriggered: win.controls.run("loadDefaults") }
                    MenuItem { text: qsTrId("common.clear"); onTriggered: win.controls.run("clear") }
                }
            }
            Button {
                id: saveButton
                text: qsTrId("common.save")
                Layout.preferredWidth: Math.max(75, Math.ceil(implicitContentWidth + leftPadding + rightPadding))
                onClicked: win.save()
            }
            Button {
                text: qsTrId("common.cancel_mnemonic")
                Layout.preferredWidth: Math.max(75, Math.ceil(implicitContentWidth + leftPadding + rightPadding))
                onClicked: win.close()
            }
        }
    }
}
