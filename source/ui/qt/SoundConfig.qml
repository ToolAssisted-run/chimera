// Chimera's Sound Configuration (Config > Sound), laid out as Chimera's
// SoundConfig: the Volume group down the left (Normal and RW & FF, each
// on or off, a slider and its number), Sound Master Enable and Mute Frame
// Advance, Output Method, the sound device, the buffer size, OK and
// Cancel. Every change is heard at once (a new device or buffer opens the
// sound again); OK keeps them, and Cancel, or closing the window any other
// way, puts back what was there when it opened (issue 813), as Configure
// On Screen Messages does. Layout and bindings only, over the session's
// sound settings.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: win
    objectName: "soundWindow"
    required property QtObject session
    property Window mainWindow: null
    title: qsTrId("sound_config.sound_configuration")
    width: 500
    height: 320
    minimumWidth: 500
    minimumHeight: 320
    modality: Qt.platform.os === "osx" ? Qt.WindowModal : Qt.ApplicationModal // a sheet on a Mac, which keeps an application-modal window over other apps (#541)
    transientParent: win.mainWindow
    readonly property var devices: JSON.parse(win.session.soundDevices)

    // the settings as they were when the window opened are held by the
    // session, and put back on closing unless OK closed it
    property bool keeping: false
    onVisibleChanged: {
        if (visible) {
            win.keeping = false
            win.session.run("findSoundDevices")
            win.session.run("holdSoundSettings")
        } else win.session.run(win.keeping ? "keepSoundSettings" : "putBackSoundSettings")
    }
    function pick(name, value) { win.session[name] = value }

    // one volume: on or off, a slider from 100 at the top to 0, and its number
    component Volume: ColumnLayout {
        id: vol
        required property string label
        required property string onSetting
        required property string volumeSetting
        property bool autoOn: false
        spacing: 2
        CheckBox {
            objectName: vol.onSetting + "-box"
            text: qsTrId("sound_config.ena")
            checked: win.session[vol.onSetting] === true
            onToggled: win.pick(vol.onSetting, checked)
            padding: 0
        }
        Label { text: vol.label }
        Slider {
            objectName: vol.volumeSetting + "-slider"
            orientation: Qt.Vertical
            from: 0; to: 100; stepSize: 1
            value: win.session[vol.volumeSetting] || 0
            onMoved: vol.set(Math.round(value))
            Layout.preferredHeight: 164
            Layout.alignment: Qt.AlignHCenter
        }
        SpinBox {
            from: 0; to: 100; editable: true
            value: win.session[vol.volumeSetting] || 0
            onValueModified: vol.set(value)
            Layout.preferredWidth: 70
        }
        // Normal's volume moved by hand turns its sound on, or off at 0, as Chimera's
        function set(v) {
            win.pick(vol.volumeSetting, v)
            if (vol.autoOn) win.pick(vol.onSetting, v !== 0)
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 9
        GroupBox {
            title: qsTrId("sound_config.volume")
            Layout.fillHeight: true
            enabled: win.session.soundOn === true
            RowLayout {
                Volume { label: qsTrId("sound_config.normal"); onSetting: "soundNormalOn"; volumeSetting: "volume"; autoOn: true }
                // RW & FF only while Normal is on
                Volume { label: qsTrId("sound_config.rw_ff"); onSetting: "soundFastOn"; volumeSetting: "fastVolume"; enabled: win.session.soundNormalOn === true }
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            RowLayout {
                ColumnLayout {
                    Layout.alignment: Qt.AlignTop
                    spacing: 0
                    CheckBox {
                        objectName: "soundOnBox"
                        text: qsTrId("sound_config.sound_master_enable")
                        checked: win.session.soundOn === true
                        onToggled: win.pick("soundOn", checked)
                        padding: 2
                    }
                    Label { text: qsTrId("sound_config.controls_whether_cores_even_generate_aud"); leftPadding: 22 }
                    CheckBox {
                        text: qsTrId("sound_config.mute_frame_advance")
                        checked: win.session.muteFrameAdvance === true
                        onToggled: win.pick("muteFrameAdvance", checked)
                        padding: 2
                        Layout.topMargin: 4
                    }
                }
                Item { Layout.fillWidth: true }
                GroupBox {
                    title: qsTrId("sound_config.output_method")
                    Layout.alignment: Qt.AlignTop
                    RadioButton { text: qsTrId("sound_config.openal"); checked: true; padding: 2 }
                }
            }
            Label { text: qsTrId("sound_config.sound_device") }
            ListView {
                boundsBehavior: Flickable.StopAtBounds
                id: deviceList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: [qsTrId("sound_config.default")].concat(win.devices)
                ScrollBar.vertical: ScrollBar { id: deviceBar }
                // the rows end where the scroll bar begins while it is shown, not under it (issue 724)
                readonly property real rowWidth: width - (deviceBar.visible ? deviceBar.width : 0)
                delegate: ItemDelegate {
                    required property int index
                    required property string modelData
                    width: deviceList.rowWidth
                    padding: 2
                    text: modelData
                    highlighted: index === 0 ? (win.session.soundDevice || "") === "" : win.session.soundDevice === modelData
                    onClicked: win.pick("soundDevice", index === 0 ? "" : modelData)
                }
                Rectangle { anchors.fill: parent; color: "transparent"; border.color: palette.mid; z: -1 }
            }
            RowLayout {
                Label { text: qsTrId("sound_config.buffer_size") }
                SpinBox {
                    from: 30; to: 250; editable: true
                    value: win.session.soundBufferMs || 100
                    onValueModified: win.pick("soundBufferMs", value)
                    Layout.preferredWidth: 90
                }
                Label { text: qsTrId("sound_config.milliseconds") }
            }
            RowLayout {
                Label { text: win.session.sound; Layout.fillWidth: true; elide: Text.ElideRight; opacity: 0.8 }
                Button { objectName: "soundOk"; text: qsTrId("common.ok_mnemonic"); onClicked: { win.keeping = true; win.close() } }
                Button { objectName: "soundCancel"; text: qsTrId("common.cancel_mnemonic"); onClicked: win.close() }
            }
        }
    }
}
