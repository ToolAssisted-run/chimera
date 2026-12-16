// Chimera's Reproducible Media Maker (Tools), laid out as its form: what it
// is for at the top; Folder (read-only) with Browse..., Format with what
// the shape is for under it, what an installed core's recipe recognised the
// folder as, Save as with its own Save as...; the bar, the file being
// written, what came of it (the file, its SHA1 and size, or why not), and
// Make (Cancel while packing) and Close. A dialog of the main window, as
// Chimera's; Escape closes it, and closing during a pack asks first, then
// stops it. Layout
// and bindings only, over the mediaMaker view model.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ChimeraDialogs

ApplicationWindow {
    id: win
    objectName: "mediaMakerWindow"
    required property QtObject vm
    // Paths, for where Browse... and Save as... start
    property QtObject paths: null
    property Window mainWindow: null
    title: qsTrId("media_maker.reproducible_media_maker")
    // as wide as always, as tall as what is shown needs (the result may be
    // lines long, the font large): never less than 380, so the form keeps its
    // old look, and never text over the buttons (issue 619)
    readonly property int wantedHeight: Math.max(380, Math.ceil(content.implicitHeight) + 2 * content.anchors.margins)
    width: 600
    height: win.wantedHeight
    minimumWidth: 600
    maximumWidth: 600
    minimumHeight: win.wantedHeight
    maximumHeight: win.wantedHeight
    modality: Qt.platform.os === "osx" ? Qt.WindowModal : Qt.ApplicationModal // a sheet on a Mac, which keeps an application-modal window over other apps (#541)
    transientParent: win.mainWindow
    flags: Qt.Dialog
    // closed while a file is being made: asked first, and the file is only
    // given up on Yes (issue 503)
    property bool closingAsked: false
    onClosing: (close) => {
        if (!win.vm.running || win.closingAsked) { win.closingAsked = false; if (win.vm.running) win.vm.run("cancel"); return }
        close.accepted = false
        stopAsk.open()
    }
    MessageDialog {
        id: stopAsk
        title: qsTrId("media_maker.reproducible_media_maker")
        text: qsTrId("media_maker.stop_making_and_close")
        buttons: MessageDialog.Yes | MessageDialog.No
        onButtonClicked: (button) => {
            if (button !== MessageDialog.Yes) return
            win.closingAsked = true
            win.close()
        }
    }
    // Make found files that look like a packed game in the folder (issue 637):
    // the view model asks, and Pack anyway or Cancel answers
    Connections {
        target: win.vm
        function onPackQuestionChanged() { if (win.vm.packQuestion !== "") packAsk.open(); else packAsk.close() }
    }
    MessageBox {
        id: packAsk
        objectName: "packAsk"
        title: qsTrId("media_maker.reproducible_media_maker")
        focus: true
        closePolicy: Popup.CloseOnEscape
        text: win.vm.packQuestion
        footer: DialogButtonBox {
            Button { objectName: "packAnywayButton"; text: qsTrId("media_maker.pack_anyway"); DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole }
            Button { objectName: "packCancelButton"; text: qsTrId("common.cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
        }
        // closed by the view model (a new folder) is not an answer
        onAccepted: if (win.vm.packQuestion !== "") win.vm.run("answerPack", [true])
        onRejected: if (win.vm.packQuestion !== "") win.vm.run("answerPack", [false])
    }
    // a path as a file dialog takes it
    function urlOf(path) { return localFiles.folderUrl(path) }
    // a dialog opened in the ROM folder set in Paths, else in the folder of
    // what was last picked in it, else where a game's dialog opens (issue
    // 702); Save as... with a file named opens where that file goes
    function browse(dialog, last) {
        if (dialog === outputDialog && win.vm.output !== "") dialog.currentFolder = win.urlOf(win.vm.output.replace(/[\\/][^\\/]*$/, ""))
        else if (win.paths) dialog.currentFolder = win.urlOf(win.paths.run("browseFolder", [last]) || "")
        dialog.open()
    }
    readonly property var extensions: [".zip", ".iso", ".img"]

    Shortcut { sequence: "Escape"; onActivated: win.close() }

    component Caption: Label { Layout.minimumWidth: 80 }

    ColumnLayout {
        id: content
        objectName: "mediaForm"
        anchors.fill: parent
        anchors.margins: 12
        spacing: 6
        Label {
            text: qsTrId("media_maker.a_folder_becomes_one_file_and")
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
            Layout.minimumHeight: 50
            verticalAlignment: Text.AlignTop
        }
        GridLayout {
            columns: 3
            columnSpacing: 0
            rowSpacing: 6
            Layout.fillWidth: true
            Caption { text: qsTrId("media_maker.folder"); Layout.row: 0; Layout.column: 0 }
            TextField {
                text: win.vm.folder
                readOnly: true
                placeholderText: win.vm.format === 2 ? qsTrId("media_maker.folder_optional") : ""
                Layout.row: 0
                Layout.column: 1
                Layout.fillWidth: true
            }
            RowLayout {
                Layout.row: 0
                Layout.column: 2
                Layout.leftMargin: 8
                spacing: 6
                Button { text: qsTrId("common.browse"); Layout.preferredWidth: 96; onClicked: win.browse(folderDialog, win.vm.folder) }
                Button {
                    objectName: "clearFolderButton"
                    text: qsTrId("common.clear")
                    visible: win.vm.format === 2 && win.vm.folder !== ""
                    enabled: !win.vm.running
                    onClicked: win.vm.run("setFolder", [""])
                }
            }
            Caption { text: qsTrId("media_maker.format"); Layout.row: 1; Layout.column: 0 }
            ComboBox {
                Layout.row: 1
                Layout.column: 1
                Layout.fillWidth: true
                model: win.vm.run("shapes").split("\n")
                currentIndex: win.vm.format
                onActivated: (i) => win.vm.format = i
            }
            Label {
                text: win.vm.formatHelp
                wrapMode: Text.WordWrap
                Layout.row: 2
                Layout.column: 1
                Layout.fillWidth: true
                Layout.minimumHeight: 36
                verticalAlignment: Text.AlignTop
            }
            // what a core's recipe recognised the folder as; empty for most folders
            Label {
                text: win.vm.recognised
                wrapMode: Text.WordWrap
                Layout.row: 3
                Layout.column: 1
                Layout.fillWidth: true
                Layout.minimumHeight: 36
                verticalAlignment: Text.AlignTop
            }
            Caption { text: qsTrId("media_maker.save_as"); Layout.row: 4; Layout.column: 0 }
            TextField { text: win.vm.output; onEditingFinished: win.vm.output = text; Layout.row: 4; Layout.column: 1; Layout.fillWidth: true }
            Button { text: qsTrId("media_maker.save_as_dialog"); Layout.row: 4; Layout.column: 2; Layout.leftMargin: 8; Layout.preferredWidth: 96; onClicked: win.browse(outputDialog, "") }
        }
        GridLayout {
            visible: win.vm.format === 2
            columns: 3
            columnSpacing: 0
            rowSpacing: 6
            Layout.fillWidth: true
            Caption { text: qsTrId("media_maker.floppy_size"); Layout.row: 0; Layout.column: 0 }
            ComboBox {
                objectName: "floppySizeBox"
                Layout.row: 0
                Layout.column: 1
                Layout.fillWidth: true
                model: win.vm.run("floppySizes").split("\n")
                currentIndex: win.vm.floppySize
                onActivated: (i) => win.vm.floppySize = i
            }
            Item { Layout.row: 0; Layout.column: 2; Layout.leftMargin: 8; Layout.preferredWidth: 96 }
            Caption { text: qsTrId("media_maker.sector_writes"); Layout.row: 1; Layout.column: 0 }
            TextField {
                objectName: "sectorWritesField"
                text: win.vm.sectorWrites
                placeholderText: "38:0:3=0606;39:0:3=0606"
                onTextEdited: win.vm.sectorWrites = text
                onEditingFinished: win.vm.sectorWrites = text
                Layout.row: 1
                Layout.column: 1
                Layout.fillWidth: true
            }
            Label {
                text: qsTrId("media_maker.sector_writes_hint")
                wrapMode: Text.WordWrap
                Layout.row: 2
                Layout.column: 1
                Layout.fillWidth: true
            }
        }
        ProgressBar { Layout.fillWidth: true; Layout.topMargin: 6; from: 0; to: 1; value: win.vm.progress }
        Label { text: win.vm.current; elide: Text.ElideRight; Layout.fillWidth: true; Layout.minimumHeight: 18 }
        Label {
            objectName: "mediaResult"
            text: win.vm.error !== "" ? win.vm.error : win.vm.result
            wrapMode: Text.WrapAnywhere
            Layout.fillWidth: true
            Layout.minimumHeight: 36
            verticalAlignment: Text.AlignTop
        }
        Item { Layout.fillHeight: true }
        RowLayout {
            Item { Layout.fillWidth: true }
            Button {
                text: win.vm.running ? qsTrId("common.cancel") : qsTrId("media_maker.make")
                Layout.preferredWidth: 96
                enabled: win.vm.running || (win.vm.output !== "" && (win.vm.folder !== "" || win.vm.format === 2))
                onClicked: win.vm.run(win.vm.running ? "cancel" : "make")
            }
            Button { text: qsTrId("common.close"); Layout.preferredWidth: 96; onClicked: win.close() }
        }
    }
    FolderDialog {
        id: folderDialog
        title: qsTrId("media_maker.the_folder_to_pack")
        onAccepted: win.vm.run("setFolder", [selectedFolder])
    }
    FileDialog {
        id: outputDialog
        title: qsTrId("media_maker.write_the_image_to")
        fileMode: FileDialog.SaveFile
        selectedFile: win.urlOf(win.vm.output)
        defaultSuffix: win.extensions[win.vm.format].substring(1)
        nameFilters: [win.vm.run("shapes").split("\n")[win.vm.format] + " (*" + win.extensions[win.vm.format] + ")", qsTrId("media_maker.all_files")]
        onAccepted: win.vm.run("setOutput", [selectedFile])
    }
}
