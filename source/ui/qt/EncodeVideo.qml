// Chimera's File > Encode Video: everything asked at once - the file, the
// ffmpeg command or a preset's, the two markers to encode between, the size
// and the sound's sync - then Start Encode winds the run there, encodes it
// and gives the machine back. Closing the window stops it. What it refuses
// is said in the status line in the error colour, as Chimera's. Capture Lua
// puts what scripts draw into the video at the machine's own size; Capture
// OSD writes the picture as the window shows it, at the size of its picture
// area, the counters and messages with it, as Chimera's. A picture whose
// size changes starts a new file, unless a size is set or One file at the
// largest size is ticked, which plays the range once first to find that
// size (issue 815). Layout and bindings only, over the encoder view model.
import QtQuick
import QtQuick.Controls
import ChimeraDialogs
import QtQuick.Layouts

ApplicationWindow {
    id: win
    objectName: "encodeVideoWindow"
    required property QtObject vm
    required property QtObject session
    required property QtObject pianoRoll
    required property QtObject paths
    required property QtObject files
    // the theme's colour for a role (Main hands it its lookup)
    property var themeColor: (role, fallback) => fallback
    title: qsTrId("encode_video.encode_video")
    width: 600
    height: 500
    minimumWidth: 600
    minimumHeight: 480
    flags: Qt.Window | Qt.WindowTitleHint | Qt.WindowSystemMenuHint | Qt.WindowMinimizeButtonHint | Qt.WindowCloseButtonHint
    property Window mainWindow: null
    transientParent: win.mainWindow
    readonly property bool running: win.vm.phase === "encoding"
    // what the window itself last refused, said over the encode's status until that changes
    property string said: ""
    Connections {
        target: win.vm
        // a change made by the view model: QQmlPropertyMap sends valueChanged only for one made from QML
        function onStatusChanged() { win.said = "" }
    }
    // a count as Chimera's N0 writes it: 1,234
    function grouped(n) { return Number(n).toLocaleString(Qt.locale("en_US"), "f", 0) }
    function fileName(path) { return path.replace(/^.*[\\/]/, "") }
    readonly property string outputFolder: win.vm.output.trim().replace(/[\\/][^\\/]*$/, "")

    // the window opens on the whole run, a file named for the project in the A/V folder
    onVisibleChanged: {
        if (!visible) return
        fromBox.currentIndex = Math.max(0, fromBox.find(qsTrId("encode_video.run_start")))
        toBox.currentIndex = Math.max(0, toBox.find(qsTrId("encode_video.run_end")))
        win.suggestFile()
        // not resizing: the size shown is the picture's own
        if (!win.vm.resize || win.vm.width === 0) useCurrentSize()
    }
    // a file named for the project (else the game) in the A/V folder; one
    // chosen by hand is kept while the same project is open (the view model decides)
    function suggestFile() {
        win.vm.run("suggestForProject", [win.paths.run("resolve", ["A/V Dumps"]) || "."])
    }
    // the project saved under another name, or another opened, while the window is open
    Connections {
        target: win.session
        function onProjectPathChanged() { if (win.visible && !win.running) win.suggestFile() }
    }
    onClosing: if (win.running) win.vm.run("stop")
    function useCurrentSize() {
        win.vm.width = win.writtenWidth > 0 ? win.writtenWidth : 640
        win.vm.height = win.writtenHeight > 0 ? win.writtenHeight : 480
    }
    // the main window's picture, and the scale it is shown at (View > Window Size)
    property Item picture: null
    property int pictureScale: 1
    // the size a frame is written at now, unless resized, as Chimera's: with
    // Capture OSD the picture area's, as the window shows it (its 2x or 3x),
    // else the machine's own pixels; 0 before the first picture
    readonly property bool pictured: win.picture !== null && win.picture.frameWidth > 0
    readonly property int writtenWidth: !win.pictured ? 0 : win.vm.captureOsd ? Math.max(1, Math.round(win.picture.width)) : win.picture.frameWidth
    readonly property int writtenHeight: !win.pictured ? 0 : win.vm.captureOsd ? Math.max(1, Math.round(win.picture.height)) : win.picture.frameHeight
    // not resizing: the size boxes say the size written, as it changes
    onWrittenWidthChanged: if (win.visible && !win.vm.resize) win.useCurrentSize()
    onWrittenHeightChanged: if (win.visible && !win.vm.resize) win.useCurrentSize()
    Timer { interval: 200; repeat: true; running: win.running; onTriggered: win.vm.run("poll") }

    function start() {
        if (win.files.exists(win.vm.output)) replaceDialog.open()
        else win.begin()
    }
    function begin() {
        win.said = ""
        win.vm.run("start")
        if (win.vm.error !== "") win.said = win.vm.error
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 8
        enabled: true

        GridLayout {
            columns: 3
            Layout.fillWidth: true
            enabled: !win.running
            Label { text: qsTrId("encode_video.output_file") }
            TextField { text: win.vm.output; Layout.fillWidth: true; onEditingFinished: win.vm.output = text }
            Button { text: qsTrId("common.browse"); onClicked: saveDialog.open() }
            Label { text: qsTrId("common.preset") }
            ComboBox {
                id: presetBox
                Layout.fillWidth: true
                Layout.columnSpan: 2
                model: win.vm.rows("presets")
                textRole: "key"
                // the preset the command is, or one's own (the language key of its name)
                currentIndex: find(win.vm.preset)
                displayText: qsTrId(win.vm.preset)
                delegate: ItemDelegate {
                    required property int index
                    required property string key
                    width: presetBox.width
                    text: qsTrId(key)
                    highlighted: presetBox.highlightedIndex === index
                }
                onActivated: (index) => win.vm.run("usePreset", [index])
            }
            Label { text: qsTrId("encode_video.ffmpeg_command") }
            TextField {
                Layout.fillWidth: true
                Layout.columnSpan: 2
                text: win.vm.command
                onTextEdited: win.vm.command = text
            }
        }
        RowLayout {
            enabled: !win.running
            Label { text: qsTrId("encode_video.from_marker") }
            ComboBox {
                id: fromBox
                Layout.fillWidth: true
                model: win.pianoRoll.rows("markers")
                textRole: "text"
                valueRole: "frame"
                displayText: currentIndex >= 0 ? currentValue + "  " + currentText : ""
                delegate: ItemDelegate { required property var model; width: fromBox.width; text: model.frame + "  " + model.text }
                onCurrentValueChanged: win.vm.fromFrame = currentValue === undefined ? 0 : currentValue
            }
            Label { text: qsTrId("encode_video.to_marker") }
            ComboBox {
                id: toBox
                Layout.fillWidth: true
                model: win.pianoRoll.rows("markers")
                textRole: "text"
                valueRole: "frame"
                displayText: currentIndex >= 0 ? currentValue + "  " + currentText : ""
                delegate: ItemDelegate { required property var model; width: toBox.width; text: model.frame + "  " + model.text }
                onCurrentValueChanged: win.vm.toFrame = currentValue === undefined ? 0 : currentValue
            }
        }
        Label {
            readonly property int frames: win.vm.toFrame - win.vm.fromFrame + 1
            text: frames > 0 ? qsTrId("encode_video.frames_to_frames").arg(String(win.vm.fromFrame)).arg(String(win.vm.toFrame)).arg(win.grouped(frames))
                             : qsTrId("encode_video.the_end_marker_is_before_the")
            color: frames > 0 ? palette.placeholderText : win.themeColor("AccentError", "#b00020")
        }
        RowLayout {
            enabled: !win.running
            CheckBox { text: qsTrId("encode_video.resize_to"); checked: win.vm.resize; onToggled: win.vm.resize = checked }
            SpinBox { from: 1; to: 8192; editable: true; value: win.vm.width; enabled: win.vm.resize; onValueModified: win.vm.width = value; Layout.preferredWidth: 100 }
            Label { text: "x" }
            SpinBox { from: 1; to: 8192; editable: true; value: win.vm.height; enabled: win.vm.resize; onValueModified: win.vm.height = value; Layout.preferredWidth: 100 }
            // the machine's picture times the window's scale (1x, 2x, 3x...), not the window's whole picture area
            Button { text: qsTrId("encode_video.current_size"); enabled: win.vm.resize
                     onClicked: win.vm.run("currentSize", [win.picture ? win.picture.pictureWidth : 0, win.picture ? win.picture.pictureHeight : 0, win.pictureScale]) }
            Label { text: win.writtenWidth > 0 ? qsTrId("encode_video.now_x").arg(win.writtenWidth).arg(win.writtenHeight) : "" }
            CheckBox { objectName: "padBox"; text: qsTrId("encode_video.pad"); checked: win.vm.pad; enabled: win.vm.resize || win.vm.oneFile; onToggled: win.vm.pad = checked }
        }
        // one file at the largest picture size, found by a first pass over the
        // range (issue 815); a size set gives one file already, so it is greyed then
        RowLayout {
            enabled: !win.running
            CheckBox { objectName: "oneFileBox"; text: qsTrId("encode_video.one_file_at_the_largest_size"); checked: win.vm.oneFile; enabled: !win.vm.resize; onToggled: win.vm.oneFile = checked }
            Label {
                objectName: "oneFileNote"
                Layout.fillWidth: true
                elide: Text.ElideRight
                text: win.vm.resize ? qsTrId("encode_video.a_size_is_set_one_file") : ""
                color: palette.placeholderText
            }
        }
        // the video at a frame rate of its own: the game's frames repeated to
        // keep to it, so a 35 frames-a-second game at 60 keeps every frame (issue 547)
        RowLayout {
            enabled: !win.running
            CheckBox { objectName: "frameRateBox"; text: qsTrId("encode_video.frame_rate_to"); checked: win.vm.changeFrameRate; onToggled: win.vm.changeFrameRate = checked }
            SpinBox { from: 1; to: 240; editable: true; value: win.vm.frameRate; enabled: win.vm.changeFrameRate; onValueModified: win.vm.frameRate = value; Layout.preferredWidth: 100 }
            Label { text: qsTrId("encode_video.frames_a_second") }
        }
        RowLayout {
            CheckBox { text: qsTrId("encode_video.sync_to_audio"); enabled: !win.running; checked: win.vm.audioSync; onToggled: win.vm.audioSync = checked }
            CheckBox { text: qsTrId("encode_video.capture_osd"); enabled: !win.running; checked: win.vm.captureOsd; onToggled: win.vm.captureOsd = checked }
            CheckBox { text: qsTrId("encode_video.capture_lua"); enabled: !win.running; checked: win.vm.captureLua; onToggled: win.vm.captureLua = checked }
        }

        ProgressBar {
            Layout.fillWidth: true
            from: 0
            to: Math.max(1, win.vm.frameCount)
            value: win.vm.framesDone
        }
        Label {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            wrapMode: Text.Wrap
            elide: Text.ElideRight
            objectName: "encodeStatus"
            text: win.said !== "" ? win.said : win.vm.status
            color: win.said !== "" || win.vm.phase === "failed" ? win.themeColor("AccentError", "#b00020") : palette.windowText
        }
        // the speakers are quiet while a video is written: these say sound is going in
        RowLayout {
            Label { text: qsTrId("encode_video.audio") }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                ProgressBar { Layout.fillWidth: true; from: 0; to: 1; value: win.vm.levelLeft }
                ProgressBar { Layout.fillWidth: true; from: 0; to: 1; value: win.vm.levelRight }
            }
        }
        Item { Layout.fillHeight: true }
        RowLayout {
            Button {
                text: qsTrId("encode_video.open_video")
                // what the last encode wrote, done or stopped; nothing while another is being written
                enabled: !win.running && win.vm.written !== "" && (win.vm.phase === "done" || win.vm.phase === "stopped")
                onClicked: {
                    if (!win.files.exists(win.vm.written)) win.said = qsTrId("encode_video.is_no_longer_there").arg(win.fileName(win.vm.written))
                    else Qt.openUrlExternally(win.files.folderUrl(win.vm.written))
                }
            }
            Button {
                text: qsTrId("common.open_folder")
                enabled: win.outputFolder !== "" && win.files.exists(win.outputFolder)
                onClicked: {
                    if (!win.files.exists(win.outputFolder)) win.said = qsTrId("encode_video.the_output_file_s_folder_does")
                    else Qt.openUrlExternally(win.files.folderUrl(win.outputFolder))
                }
            }
            Button { text: qsTrId("common.restore_defaults"); enabled: !win.running; onClicked: win.vm.run("restoreDefaults") }
            Item { Layout.fillWidth: true }
            Button { text: qsTrId("encode_video.start_encode"); enabled: !win.running && win.vm.toFrame >= win.vm.fromFrame; onClicked: win.start() }
            Button { text: qsTrId("common.stop"); enabled: win.running; onClicked: win.vm.run("stop") }
            Button { text: qsTrId("common.close"); onClicked: win.close() }
        }
    }

    FileDialog {
        id: saveDialog
        title: qsTrId("encode_video.write_the_video_to")
        fileMode: FileDialog.SaveFile
        // where the file is now, and its name, as Chimera's opens
        currentFolder: win.outputFolder !== "" ? win.files.folderUrl(win.outputFolder) : ""
        selectedFile: win.vm.output !== "" ? win.files.folderUrl(win.vm.output) : ""
        defaultSuffix: "mp4"
        nameFilters: [qsTrId("encode_video.mp4_files_mp4"), qsTrId("encode_video.avi_files_avi"), qsTrId("encode_video.matroska_files_mkv"), qsTrId("encode_video.all_files")]
        onAccepted: win.vm.output = win.files.localPath(selectedFile)
    }
    // a video already at that name is not replaced without asking, as Chimera's
    MessageBox {
        id: replaceDialog
        title: qsTrId("encode_video.replace_the_video")
        standardButtons: Dialog.Yes | Dialog.No
        text: qsTrId("encode_video.already_exists_replace_it_with_this").arg(win.vm.output.replace(/^.*[\\/]/, ""))
        onAccepted: win.begin()
        onRejected: win.said = qsTrId("encode_video.was_kept_pick_another_name_to").arg(win.fileName(win.vm.output))
    }
}
