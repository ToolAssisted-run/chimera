// Help > Export Core Log...'s questions, as the main window asks them: what
// the core log is, before where it goes (issue 498); where it goes, which
// starts in the open core's own folder of Output, made as the dialog opens,
// as a core's other files do (issues 655, 717, 722), and in the Output
// folder itself while no core is open; then a restart offered, so the log
// covers the core from its start. While the log is kept, whether to stop
// it. Layout and bindings only, over the session's and Paths' view models.
import QtQuick
import QtQuick.Controls
import ChimeraDialogs

Item {
    id: coreLog
    required property QtObject session
    required property QtObject paths
    // Yes to the restart: the main window's, which asks about changes not saved first
    signal rebootAsked()
    anchors.fill: parent

    // the menu entry: the log's first question, or, while it is kept, whether to stop it
    function ask() {
        if (coreLog.session.coreLogPath !== "") {
            offDialog.size = coreLog.session.run("coreLogSize")
            offDialog.open()
        } else aboutDialog.open()
    }

    // what the core log is, before where it goes (issue 498)
    Dialog {
        id: aboutDialog
        objectName: "coreLogAboutDialog"
        title: qsTrId("main.export_core_log")
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        Label {
            text: qsTrId("main.the_core_log_is_a_text_file")
            wrapMode: Text.WordWrap
            width: 420
        }
        // offered in the open core's folder of Output, made for it (issue 722);
        // with no core open, the Output folder itself
        onAccepted: {
            const core = coreLog.session.isOpen ? coreLog.session.coreId : ""
            const folder = coreLog.paths.run("outputFor", [core, true]) || ""
            fileDialog.currentFolder = localFiles.folderUrl(folder)
            const name = coreLog.session.run("coreLogName")
            fileDialog.selectedFile = folder !== "" ? localFiles.folderUrl(folder + "/" + name) : "file:///" + name
            fileDialog.open()
        }
    }
    FileDialog {
        id: fileDialog
        objectName: "coreLogFileDialog"
        title: qsTrId("main.export_core_log")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "txt"
        nameFilters: [qsTrId("main.text_files_txt")]
        onAccepted: {
            if (coreLog.session.run("startCoreLog", [selectedFile]) === undefined) return
            if (coreLog.session.isOpen) rebootDialog.open()
            else infoDialog.open()
        }
    }
    Dialog {
        id: rebootDialog
        title: qsTrId("main.export_core_log")
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Yes | Dialog.No
        Label {
            text: qsTrId("main.the_core_log_is_on_reboot")
            wrapMode: Text.WordWrap
            width: 420
        }
        onAccepted: coreLog.rebootAsked()
    }
    Dialog {
        id: infoDialog
        title: qsTrId("main.export_core_log")
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok
        Label {
            text: qsTrId("main.the_core_log_is_on_load")
            wrapMode: Text.WordWrap
            width: 420
        }
    }
    Dialog {
        id: offDialog
        property var size: 0
        title: qsTrId("main.export_core_log")
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Yes | Dialog.No
        Label {
            text: qsTrId("main.the_core_log_is_on_and").arg(coreLog.session.coreLogPath).arg(String(Math.round(offDialog.size / 1024)))
            wrapMode: Text.WordWrap
            width: 420
        }
        onAccepted: coreLog.session.run("stopCoreLog")
    }
}
