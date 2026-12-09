// Config > Speed/Skip, as Chimera's: the throttle, VSync, running
// unthrottled and what Turbo and unthrottled draw, and the speed. Its own
// part over the session, so that a test can open it (issue 767). Layout and
// bindings only; the main window gives the rows their keys (its delegate)
// and shows the notes.
import QtQuick
import QtQuick.Controls

Menu {
    id: speedSkip
    required property QtObject session
    // a note over the picture, for the main window to show
    signal note(string text)
    title: qsTrId("main.speed_skip"); icon.source: "qrc:/chimera/menu/SpeedSkip.png"
    // one of the three, or none: each ticked turns the others off, as Chimera's;
    // the throttle follows the row's tick, so a click on the one ticked turns it off
    Action {
        text: qsTrId("main.clock_throttle"); checkable: true; checked: speedSkip.session.throttle === "clock"
        onTriggered: speedSkip.session.throttle = checked ? "clock" : ""
    }
    Action {
        text: qsTrId("main.audio_throttle"); checkable: true; checked: speedSkip.session.throttle === "audio"; enabled: speedSkip.session.soundOn
        onTriggered: speedSkip.session.throttle = checked ? "audio" : ""
    }
    Action {
        text: qsTrId("main.vsync_throttle"); checkable: true; checked: speedSkip.session.throttle === "vsync"
        onTriggered: {
            speedSkip.session.throttle = checked ? "vsync" : ""
            // the throttle needs the window at the screen's refresh
            if (speedSkip.session.throttle === "vsync" && !speedSkip.session.vsyncEnabled) {
                speedSkip.session.vsyncEnabled = true
                speedSkip.note(qsTrId("main.display_vsync_is_set_to_on"))
            }
        }
    }
    MenuDivider {}
    Action {
        text: qsTrId("main.vsync_enabled"); checkable: true; checked: speedSkip.session.vsyncEnabled
        onTriggered: {
            speedSkip.session.vsyncEnabled = checked
            speedSkip.note(qsTrId("main.display_vsync_is_set_to_from").arg(checked ? qsTrId("main.on") : qsTrId("main.off")))
        }
    }
    MenuDivider {}
    Action {
        property string hotkey: "Toggle Throttle"
        text: qsTrId("main.unthrottled"); checkable: true; checked: speedSkip.session.unthrottled
        onTriggered: speedSkip.session.unthrottled = checked
    }
    // the frame skip's one setting left (owner, 2026-10-24)
    Menu {
        delegate: MenuEntry {}
        id: fastDrawMenu
        objectName: "fastDrawMenu"
        title: qsTrId("main.turbo_unthrottled_draws")
        Instantiator {
            model: 10
            delegate: ChoiceEntry {
                required property int index
                text: index === 0 ? qsTrId("main.every_frame") : qsTrId("main.1_in").arg(index + 1)
                value: index + 1
                chosen: speedSkip.session.fastDrawOneIn
                onPicked: (v) => speedSkip.session.fastDrawOneIn = v
            }
            onObjectAdded: (index, object) => fastDrawMenu.insertItem(index, object)
            onObjectRemoved: (index, object) => fastDrawMenu.removeItem(object)
        }
    }
    MenuDivider {}
    // one speed always ticked while the clock throttles: the one ticked clicked again stays ticked (issue 767)
    ChoiceAction { text: qsTrId("main.speed_50"); enabled: speedSkip.session.throttle === "clock"; value: 50; chosen: speedSkip.session.speedPercent; onPicked: (v) => speedSkip.session.speedPercent = v }
    ChoiceAction { text: qsTrId("main.speed_75"); enabled: speedSkip.session.throttle === "clock"; value: 75; chosen: speedSkip.session.speedPercent; onPicked: (v) => speedSkip.session.speedPercent = v }
    ChoiceAction { text: qsTrId("main.speed_100"); enabled: speedSkip.session.throttle === "clock"; value: 100; chosen: speedSkip.session.speedPercent; onPicked: (v) => speedSkip.session.speedPercent = v }
    ChoiceAction { text: qsTrId("main.speed_150"); enabled: speedSkip.session.throttle === "clock"; value: 150; chosen: speedSkip.session.speedPercent; onPicked: (v) => speedSkip.session.speedPercent = v }
    ChoiceAction { text: qsTrId("main.speed_200"); enabled: speedSkip.session.throttle === "clock"; value: 200; chosen: speedSkip.session.speedPercent; onPicked: (v) => speedSkip.session.speedPercent = v }
    ChoiceAction { text: qsTrId("main.speed_400"); enabled: speedSkip.session.throttle === "clock"; value: 400; chosen: speedSkip.session.speedPercent; onPicked: (v) => speedSkip.session.speedPercent = v }
}
